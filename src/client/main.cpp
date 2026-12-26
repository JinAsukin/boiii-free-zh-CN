#include <std_include.hpp>

#include <curl/curl.h>
#include <utils/string.hpp>

#include <loader/component_loader.hpp>
#include <loader/loader.hpp>

#include <utils/com.hpp>
#include <utils/cryptography.hpp>
#include <utils/flags.hpp>
#include <utils/hook.hpp>
#include <utils/http.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/progress_ui.hpp>

#include <steam/steam.hpp>
#include <steam/voice.hpp>

#include "component/updater.hpp"
#include "launcher/html/html_window.hpp"
#include "launcher/launcher.hpp"

#include <shlobj.h>
#include <tlhelp32.h>

namespace {
volatile bool g_call_tls_callbacks = false;

DECLSPEC_NORETURN void WINAPI exit_hook(const uint32_t code) {
  component_loader::pre_destroy();
  ExitProcess(code);
}

std::pair<void *, void *> patch_steam_import(const std::string &func,
                                             void *function) {
  static const utils::nt::library game{};

  void *game_entry = game.get_iat_entry("steam_api64.dll", func);
  if (game_entry == nullptr) {
    // throw std::runtime_error("Import '" + func + "' not found!");
    return {nullptr, nullptr};
  }

  utils::hook::set(game_entry, function);
  return {game_entry, game_entry};
}

bool restart_app_if_necessary_stub() {
  const std::string steam_path = steam::SteamAPI_GetSteamInstallPath();
  if (steam_path.empty() ||
      !utils::io::file_exists(steam_path + "/steam.exe")) {
    game::show_error(
        "\350\277\220\350\241\214\346\270\270\346\210\217\351\234\200\350\246\201\345\256\211\350\243\205 Steam\357\274\214\350\257\267\345\205\210\345\256\211\350\243\205 Steam\357\274\201");
    ShellExecuteA(nullptr, "open", "https://store.steampowered.com/about/",
                  nullptr, nullptr, SW_SHOWNORMAL);
    TerminateProcess(GetCurrentProcess(), 1);
  }

  patch_steam_import("SteamAPI_Shutdown", steam::SteamAPI_Shutdown);

  game::trace("Executing component post_unpack");
  component_loader::post_unpack();
  game::trace("Executing component post_unpack");
  return steam::SteamAPI_RestartAppIfNecessary();
}

BOOL set_process_dpi_aware_stub() {
  component_loader::post_unpack();
  return SetProcessDPIAware();
}

void patch_imports() {
  patch_steam_import("SteamAPI_RegisterCallback",
                     steam::SteamAPI_RegisterCallback);
  patch_steam_import("SteamAPI_RegisterCallResult",
                     steam::SteamAPI_RegisterCallResult);
  patch_steam_import("SteamGameServer_Shutdown",
                     steam::SteamGameServer_Shutdown);
  patch_steam_import("SteamGameServer_RunCallbacks",
                     steam::SteamGameServer_RunCallbacks);
  patch_steam_import("SteamGameServer_GetHSteamPipe",
                     steam::SteamGameServer_GetHSteamPipe);
  patch_steam_import("SteamGameServer_GetHSteamUser",
                     steam::SteamGameServer_GetHSteamUser);
  patch_steam_import("SteamInternal_GameServer_Init",
                     steam::SteamInternal_GameServer_Init);
  patch_steam_import("SteamAPI_UnregisterCallResult",
                     steam::SteamAPI_UnregisterCallResult);
  patch_steam_import("SteamAPI_UnregisterCallback",
                     steam::SteamAPI_UnregisterCallback);
  patch_steam_import("SteamAPI_RunCallbacks", steam::SteamAPI_RunCallbacks);
  patch_steam_import("SteamInternal_CreateInterface",
                     steam::SteamInternal_CreateInterface);
  patch_steam_import("SteamAPI_GetHSteamUser", steam::SteamAPI_GetHSteamUser);
  patch_steam_import("SteamAPI_GetHSteamPipe", steam::SteamAPI_GetHSteamPipe);
  patch_steam_import("SteamAPI_Init", steam::SteamAPI_Init);
  // patch_steam_import("SteamAPI_Shutdown", steam::SteamAPI_Shutdown);
  patch_steam_import("SteamAPI_RestartAppIfNecessary",
                     restart_app_if_necessary_stub);

  const utils::nt::library game{};
  utils::hook::set(game.get_iat_entry("kernel32.dll", "ExitProcess"),
                   exit_hook);
  utils::hook::set(game.get_iat_entry("user32.dll", "SetProcessDPIAware"),
                   set_process_dpi_aware_stub);
}

void remove_crash_file() {
  const utils::nt::library game{};
  const std::filesystem::path game_file = game.get_path();
  std::filesystem::path game_path = std::filesystem::path(game_file);
  game_path.replace_extension(".start");

  utils::io::remove_file(game_path);
}

struct patch_install_cancelled : std::exception {};

constexpr uint32_t SUPPORTED_CLIENT_CHECKSUM = 0x6531394;

constexpr const char SUPPORTED_CLIENT_PATCH_URL[] =
    "https://archive.org/download/black-ops-3_20260926/BlackOps3.exe";
constexpr const char BACKUP_SUPPORTED_CLIENT_PATCH_URL[] =
    "https://archive.org/download/black-ops-3_20260927/BlackOps3.exe";
constexpr const char SUPPORTED_CLIENT_PATCH_SHA1[] =
    "9D03F81086112113BFB1DD22B8538B9398AC3B9B";

enum class client_binary_state : uint8_t {
  supported,
  incompatible,
  unreadable,
};

std::optional<uint32_t> get_pe_checksum(const std::filesystem::path &file) {
  std::ifstream stream(file, std::ios::binary);
  if (stream.is_open()) {
    IMAGE_DOS_HEADER dos_header{};
    stream.read(reinterpret_cast<char *>(&dos_header), sizeof(dos_header));
    if (stream && dos_header.e_magic == IMAGE_DOS_SIGNATURE) {
      stream.seekg(dos_header.e_lfanew, std::ios::beg);

      uint32_t signature = 0;
      stream.read(reinterpret_cast<char *>(&signature), sizeof(signature));
      if (stream && signature == IMAGE_NT_SIGNATURE) {
        IMAGE_FILE_HEADER file_header{};
        stream.read(reinterpret_cast<char *>(&file_header),
                    sizeof(file_header));
        if (stream) {
          WORD optional_magic = 0;
          stream.read(reinterpret_cast<char *>(&optional_magic),
                      sizeof(optional_magic));
          if (stream) {
            stream.seekg(-static_cast<std::streamoff>(sizeof(optional_magic)),
                         std::ios::cur);

            if (optional_magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
              IMAGE_OPTIONAL_HEADER64 optional_header{};
              stream.read(reinterpret_cast<char *>(&optional_header),
                          sizeof(optional_header));
              if (stream) {
                return optional_header.CheckSum;
              }
            }

            if (optional_magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
              IMAGE_OPTIONAL_HEADER32 optional_header{};
              stream.read(reinterpret_cast<char *>(&optional_header),
                          sizeof(optional_header));
              if (stream) {
                return optional_header.CheckSum;
              }
            }
          }
        }
      }
    }
  }

  return std::nullopt;
}

bool has_expected_client_patch_hash(const std::filesystem::path &file) {
  std::ifstream stream(file, std::ios::binary);
  return stream.is_open() && utils::cryptography::sha1::compute(stream, true) ==
                                 SUPPORTED_CLIENT_PATCH_SHA1;
}

client_binary_state
classify_client_binary(const std::filesystem::path &client_binary) {
  const std::optional<uint32_t> checksum = get_pe_checksum(client_binary);
  if (!checksum.has_value()) {
    return client_binary_state::unreadable;
  }

  if (*checksum == SUPPORTED_CLIENT_CHECKSUM) {
    return client_binary_state::supported;
  }

  return client_binary_state::incompatible;
}

std::vector<uint32_t> get_running_client_binary_process_ids() {
  std::vector<uint32_t> pids{};
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return pids;
  }

  auto _ = gsl_lite::finally([&]() { CloseHandle(snapshot); });

  PROCESSENTRY32W process_entry{};
  process_entry.dwSize = sizeof(process_entry);
  const DWORD self_pid = GetCurrentProcessId();

  if (Process32FirstW(snapshot, &process_entry) != 0) {
    while (Process32NextW(snapshot, &process_entry) != 0) {
      if (process_entry.th32ProcessID != self_pid &&
          _wcsicmp(process_entry.szExeFile, L"BlackOps3.exe") == 0) {
        pids.emplace_back(process_entry.th32ProcessID);
      }
    };
  }

  return pids;
}

bool is_client_binary_process_running() {
  return !get_running_client_binary_process_ids().empty();
}

void close_running_client_binary_processes() {
  const std::vector<uint32_t> pids = get_running_client_binary_process_ids();
  for (const uint32_t pid : pids) {
    const HANDLE process =
        OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (process == nullptr) {
      throw std::runtime_error(
          "\345\256\211\350\243\205\350\241\245\344\270\201\345\211\215\346\227\240\346\263\225\350\256\277\351\227\256\350\277\220\350\241\214\344\270\255\347\232\204 BlackOps3.exe \350\277\233\347\250\213\343\200\202");
    }

    auto _ = gsl_lite::finally([&]() { CloseHandle(process); });

    if (TerminateProcess(process, 0) == 0) {
      const DWORD error = GetLastError();
      throw std::runtime_error(
          std::string("\345\256\211\350\243\205\350\241\245\344\270\201\345\211\215\346\227\240\346\263\225\345\205\263\351\227\255\350\277\220\350\241\214\344\270\255\347\232\204 BlackOps3.exe \350\277\233\347\250\213\357\274\210\351\224\231\350\257\257 ") +
          std::to_string(error) + ").");
    }

    const DWORD wait_result = WaitForSingleObject(process, 15000);
    if (wait_result != WAIT_OBJECT_0) {
      throw std::runtime_error(
          "BlackOps3.exe \346\234\252\345\217\212\346\227\266\345\205\263\351\227\255\357\274\214\346\227\240\346\263\225\345\256\211\350\243\205\350\241\245\344\270\201\343\200\202");
    }
  }
}

constexpr const char MANUAL_CLIENT_PATCH_MESSAGE[] =
    "\346\243\200\346\265\213\345\210\260\344\270\215\345\205\274\345\256\271\347\232\204\346\270\270\346\210\217\347\211\210\346\234\254\357\274\232\n\345\267\262\345\256\211\350\243\205\347\232\204 BlackOps3.exe \347\211\210\346\234\254\344\270\216\346\255\244 BOIII \346\236\204\345\273\272\344\270\215\345\205\274\345\256\271\343\200\202\n\351\200\232\345\270\270\346\230\257\345\233\240\344\270\272\343\200\212\351\273\221\350\211\262\350\241\214\345\212\250 3\343\200\213\350\242\253\346\233\264\346\226\260\344\272\206\357\274\214\350\200\214 BOIII \351\234\200\350\246\201\350\276\203\346\227\247\347\232\204\345\205\274\345\256\271\347\211\210 BlackOps3.exe\343\200\202\n\344\277\256\345\244\215\346\226\271\346\263\225\357\274\232\344\270\213\350\275\275\345\205\274\345\256\271\347\232\204 BlackOps3.exe \345\271\266\346\233\277\346\215\242\346\270\270\346\210\217\347\233\256\345\275\225\344\270\255\347\232\204\346\226\207\344\273\266\343\200\202\n\344\275\240\345\217\257\344\273\245\345\234\250 \350\256\276\347\275\256 => \350\241\245\344\270\201 \344\270\255\346\211\276\345\210\260\344\270\213\350\275\275\351\223\276\346\216\245\343\200\202";

std::string get_client_patch_prompt_message(const client_binary_state /*state*/,
                                            const bool close_running_game) {
  const char *close_message =
      close_running_game
          ? "\n\nBlack Ops 3 \345\267\262\345\234\250\350\277\220\350\241\214\343\200\202\350\241\245\344\270\201\345\207\206\345\244\207\345\245\275\345\220\216 BOIII \344\274\232\345\205\263\351\227\255\345\256\203\357\274\214\347\204\266\345\220\216\347\273\247\347\273\255\345\220\257\345\212\250\343\200\202"
          : "";

  return std::string(
             "\345\267\262\345\256\211\350\243\205\347\232\204 BlackOps3.exe \347\211\210\346\234\254\344\270\216\346\255\244 BOIII \346\236\204\345\273\272\344\270\215\345\205\274\345\256\271\343\200\202\n\n\351\200\232\345\270\270\346\230\257\345\233\240\344\270\272\343\200\212\351\273\221\350\211\262\350\241\214\345\212\250 3\343\200\213\350\242\253\346\233\264\346\226\260\344\272\206\357\274\214\350\200\214 BOIII \351\234\200\350\246\201\350\276\203\346\227\247\347\232\204\345\205\274\345\256\271\347\211\210 BlackOps3.exe\343\200\202\n\nBOIII \345\217\257\344\273\245\345\234\250\345\220\257\345\212\250\345\211\215\350\207\252\345\212\250\344\270\213\350\275\275\345\271\266\345\256\211\350\243\205\345\205\274\345\256\271\347\232\204 BlackOps3.exe\343\200\202") +
         close_message +
         "\n\n\347\202\271\345\207\273\343\200\214\347\241\256\345\256\232\343\200\215\344\270\213\350\275\275\357\274\214\346\210\226\347\202\271\345\207\273\343\200\214\345\217\226\346\266\210\343\200\215\345\260\235\350\257\225\347\224\250\345\275\223\345\211\215\347\232\204 BlackOps3.exe \347\273\247\347\273\255\343\200\202";
}

bool prompt_to_install_client_patch(const client_binary_state state,
                                    const bool close_running_game) {
  return !game::is_headless() &&
         MessageBoxW(
             nullptr,
             utils::string::utf8_to_wide(
                 get_client_patch_prompt_message(state, close_running_game))
                 .c_str(),
             L"BOIII \u8865\u4e01\u5b89\u88c5\u5668",
             MB_OKCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST) ==
             IDOK;
}

std::string format_download_size(const size_t bytes) {
  const double kilobytes = static_cast<double>(bytes) / 1024.0;
  const double megabytes = kilobytes / 1024.0;
  const double gigabytes = megabytes / 1024.0;

  if (gigabytes >= 1.0) {
    return std::format("{:.2f} GB", gigabytes);
  }
  if (megabytes >= 1.0) {
    return std::format("{:.2f} MB", megabytes);
  }
  if (kilobytes >= 1.0) {
    return std::format("{:.2f} KB", kilobytes);
  }
  return std::format("{} B", bytes);
}

void install_supported_client_binary(
    const std::string_view &url, const std::filesystem::path &client_binary,
    const bool allow_close_running_client_binary) {
  utils::progress_ui progress(false);
  progress.set_title("BOIII \350\241\245\344\270\201\345\256\211\350\243\205\345\231\250");
  progress.set_line(1, "\346\255\243\345\234\250\344\270\213\350\275\275\345\205\274\345\256\271\347\232\204 BlackOps3.exe...");
  progress.set_line(2, "\346\255\243\345\234\250\345\207\206\345\244\207\344\270\213\350\275\275...");
  progress.show(true);

  const std::filesystem::path temp_binary =
      std::filesystem::path(client_binary.string() + ".boiii_download");
  const std::filesystem::path backup_binary =
      std::filesystem::path(client_binary.string() + ".boiii_backup");

  auto cleanup_temp =
      gsl_lite::finally([&]() { utils::io::remove_file(temp_binary); });

  std::ofstream temp_stream(temp_binary, std::ios::binary | std::ios::trunc);
  if (!temp_stream.is_open()) {
    throw std::runtime_error("\346\227\240\346\263\225\345\234\250\346\270\270\346\210\217\347\233\256\345\275\225\344\270\255\345\210\233\345\273\272\344\270\264\346\227\266\350\241\245\344\270\201\346\226\207\344\273\266\343\200\202");
  }

  std::chrono::steady_clock::time_point last_progress_update =
      std::chrono::steady_clock::time_point{};
  bool has_total_size = false;
  size_t latest_total_size = 0;
  const int32_t curl_code = utils::http::get_data_stream(
      url, {},
      [&](const size_t downloaded, const size_t total_size) {
        if (progress.is_cancelled()) {
          throw patch_install_cancelled{};
        }

        latest_total_size = total_size;

        const std::chrono::steady_clock::time_point now =
            std::chrono::steady_clock::now();
        if (last_progress_update == std::chrono::steady_clock::time_point{} ||
            (now - last_progress_update) >= 125ms) {
          if (total_size > 0) {
            if (!has_total_size) {
              progress.set_marquee(false);
              has_total_size = true;
            }

            progress.set_progress(downloaded, total_size);
            progress.set_line(2, "Downloaded " +
                                     format_download_size(downloaded) + " / " +
                                     format_download_size(total_size));
          } else {
            progress.set_line(2,
                              "Downloaded " + format_download_size(downloaded));
          }

          last_progress_update = now;
        }
      },
      [&](const char *data, const size_t size) {
        temp_stream.write(data, static_cast<std::streamsize>(size));
        if (!temp_stream || !temp_stream.is_open()) {
          throw std::runtime_error(
              "\345\206\231\345\205\245\345\267\262\344\270\213\350\275\275\347\232\204 BlackOps3.exe \350\241\245\344\270\201\346\227\266\345\244\261\350\264\245\343\200\202");
        }
      });

  temp_stream.flush();
  temp_stream.close();

  if (progress.is_cancelled()) {
    throw patch_install_cancelled{};
  }

  if (curl_code != CURLE_OK) {
    throw std::runtime_error("\344\270\213\350\275\275\345\205\274\345\256\271\347\232\204 BlackOps3.exe \350\241\245\344\270\201\345\244\261\350\264\245\357\274\214\350\257\267\347\250\215\345\220\216\345\206\215\350\257\225\343\200\202");
  }

  progress.set_marquee(false);
  progress.set_progress(latest_total_size > 0 ? latest_total_size : 1,
                        latest_total_size > 0 ? latest_total_size : 1);
  progress.set_line(1, "\346\255\243\345\234\250\346\240\241\351\252\214\345\267\262\344\270\213\350\275\275\347\232\204 BlackOps3.exe...");
  progress.set_line(2, temp_binary.filename().string());

  const std::optional<uint32_t> downloaded_checksum =
      get_pe_checksum(temp_binary);
  if (!has_expected_client_patch_hash(temp_binary) || !downloaded_checksum ||
      *downloaded_checksum != SUPPORTED_CLIENT_CHECKSUM) {
    throw std::runtime_error(
        "\344\270\213\350\275\275\347\232\204 BlackOps3.exe \350\241\245\344\270\201\344\270\216\346\255\244 BOIII \347\211\210\346\234\254\346\234\237\346\234\233\347\232\204\345\205\274\345\256\271\347\211\210\346\234\254\344\270\215\347\254\246\343\200\202");
  }

  if (is_client_binary_process_running()) {
    if (!allow_close_running_client_binary) {
      throw std::runtime_error(
          "Black Ops 3 \344\273\215\345\234\250\350\277\220\350\241\214\357\274\214BOIII \346\227\240\346\263\225\346\233\277\346\215\242 BlackOps3.exe\343\200\202");
    }

    progress.set_line(1, "\346\255\243\345\234\250\345\205\263\351\227\255\350\277\220\350\241\214\344\270\255\347\232\204 BlackOps3.exe...");
    progress.set_line(2, "\346\255\243\345\234\250\347\255\211\345\276\205 Black Ops 3 \351\200\200\345\207\272...");
    close_running_client_binary_processes();
  }

  utils::io::remove_file(backup_binary);
  const bool moved_original = MoveFileExW(
      client_binary.wstring().c_str(), backup_binary.wstring().c_str(),
      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  if (!moved_original) {
    throw std::runtime_error("\345\256\211\350\243\205\350\241\245\344\270\201\345\211\215\357\274\214\346\227\240\346\263\225\347\247\273\345\274\200\345\275\223\345\211\215\347\232\204 BlackOps3.exe\343\200\202");
  }

  bool installed = false;
  const auto restore_backup = gsl_lite::finally([&]() {
    if (!installed) {
      MoveFileExW(backup_binary.wstring().c_str(),
                  client_binary.wstring().c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
  });

  progress.set_line(1, "\346\255\243\345\234\250\346\233\277\346\215\242 BlackOps3.exe...");
  progress.set_line(2, client_binary.string());

  if (MoveFileExW(temp_binary.wstring().c_str(),
                  client_binary.wstring().c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
    throw std::runtime_error(
        "\346\227\240\346\263\225\347\224\250\344\270\213\350\275\275\347\232\204\350\241\245\344\270\201\346\233\277\346\215\242 BlackOps3.exe\343\200\202");
  }

  const client_binary_state installed_state =
      classify_client_binary(client_binary);
  if (installed_state != client_binary_state::supported) {
    throw std::runtime_error("BlackOps3.exe \345\267\262\346\233\277\346\215\242\357\274\214\344\275\206\346\226\260\346\226\207\344\273\266\344\273\215\344\270\216\346\255\244 BOIII \347\211\210\346\234\254\344\270\215\345\205\274\345\256\271\343\200\202");
  }

  installed = true;
  utils::io::remove_file(backup_binary);

  progress.set_line(1, "BlackOps3.exe \346\233\264\346\226\260\346\210\220\345\212\237\343\200\202");
  progress.set_line(2, "\346\255\243\345\234\250\347\273\247\347\273\255\345\220\257\345\212\250...");
  std::this_thread::sleep_for(350ms);
}

void ensure_compatible_client_binary(
    const std::filesystem::path &client_binary) {
  const client_binary_state state = classify_client_binary(client_binary);
  switch (state) {
  case client_binary_state::incompatible: {
    const bool close_running_game = is_client_binary_process_running();
    if (prompt_to_install_client_patch(state, close_running_game)) {
      try {
        install_supported_client_binary(SUPPORTED_CLIENT_PATCH_URL,
                                        client_binary, close_running_game);
      } catch (...) {
        install_supported_client_binary(BACKUP_SUPPORTED_CLIENT_PATCH_URL,
                                        client_binary, close_running_game);
      }
    }
    break;
  }
  default: {
    break;
  }
  }
}

PIMAGE_TLS_CALLBACK *get_tls_callbacks() {
  const utils::nt::library game{};
  const IMAGE_DATA_DIRECTORY &entry =
      game.get_optional_header()->DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
  if (entry.VirtualAddress != 0u && entry.Size != 0u) {
    const IMAGE_TLS_DIRECTORY *tls_dir =
        reinterpret_cast<IMAGE_TLS_DIRECTORY *>(game.get_ptr() +
                                                entry.VirtualAddress);
    return reinterpret_cast<PIMAGE_TLS_CALLBACK *>(tls_dir->AddressOfCallBacks);
  }
  return nullptr;
}

void run_tls_callbacks(const uint32_t reason) {
  if (g_call_tls_callbacks) {
    PIMAGE_TLS_CALLBACK *callback = get_tls_callbacks();
    while (callback != nullptr && *callback != nullptr) {
      (*callback)(GetModuleHandleA(nullptr), reason, nullptr);
      ++callback;
    }
  }
}

[[maybe_unused]] thread_local struct tls_runner {
  tls_runner() { run_tls_callbacks(DLL_THREAD_ATTACH); }

  ~tls_runner() { run_tls_callbacks(DLL_THREAD_DETACH); }
} tls_runner;

FARPROC load_process(const std::string &procname) {
  const utils::nt::library proc = loader::load_binary(procname);

  PEB *const peb = reinterpret_cast<PEB *const>(__readgsqword(0x60));
  peb->Reserved3[1] = proc.get_ptr();
  static_assert(offsetof(PEB, Reserved3[1]) == 0x10);

  return reinterpret_cast<FARPROC>(proc.get_ptr() +
                                   proc.get_relative_entry_point());
}

bool handle_process_runner() {
  const char *const command = "-proc ";
  const char *parent_proc = strstr(GetCommandLineA(), command);

  if (parent_proc != nullptr) {
    const uint32_t pid =
        static_cast<uint32_t>(atoi(parent_proc + strlen(command)));
    const utils::nt::handle<> process_handle =
        OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (process_handle) {
      WaitForSingleObject(process_handle, INFINITE);
    }

    return true;
  }

  return false;
}

void enable_dpi_awareness() {
  const utils::nt::library user32{"user32.dll"};

  {
    BOOL(WINAPI * set_dpi)(DPI_AWARENESS_CONTEXT) =
        user32 ? user32.get_proc<BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT)>(
                     "SetProcessDpiAwarenessContext")
               : nullptr;
    if (set_dpi != nullptr) {
      set_dpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
      return;
    }
  }

  {
    const utils::nt::library shcore{"shcore.dll"};
    HRESULT(WINAPI * set_dpi)(PROCESS_DPI_AWARENESS) =
        shcore ? shcore.get_proc<HRESULT(WINAPI *)(PROCESS_DPI_AWARENESS)>(
                     "SetProcessDpiAwareness")
               : nullptr;
    if (set_dpi != nullptr) {
      set_dpi(PROCESS_PER_MONITOR_DPI_AWARE);
      return;
    }
  }

  {
    BOOL(WINAPI * set_dpi)() =
        user32 ? user32.get_proc<BOOL(WINAPI *)()>("SetProcessDPIAware")
               : nullptr;
    if (set_dpi != nullptr) {
      set_dpi();
    }
  }
}

void trigger_high_performance_gpu_switch() {
  // Make sure to link D3D11, as this might trigger high performance GPU
  [[maybe_unused]] static volatile PFN_D3D11_CREATE_DEVICE _ =
      &D3D11CreateDevice;

  const utils::nt::registry_key key = utils::nt::open_or_create_registry_key(
      HKEY_CURRENT_USER, R"(Software\Microsoft\DirectX\UserGpuPreferences)");
  if (key) {

    const utils::nt::library self = utils::nt::library::get_by_address(
        &trigger_high_performance_gpu_switch);
    const std::wstring path = self.get_path().make_preferred().wstring();

    if (RegQueryValueExW(key, path.data(), nullptr, nullptr, nullptr,
                         nullptr) == ERROR_FILE_NOT_FOUND) {
      const std::wstring data = L"GpuPreference=2;";
      RegSetValueExW(key, self.get_path().make_preferred().wstring().data(), 0,
                     REG_SZ, reinterpret_cast<const BYTE *>(data.data()),
                     static_cast<uint32_t>((data.size() + 1u) * 2));
    }
  }
}

void validate_non_network_share() {
  const utils::nt::library self =
      utils::nt::library::get_by_address(&validate_non_network_share);
  const std::filesystem::path path = self.get_path().make_preferred();
  const std::wstring wpath = path.wstring();
  if (wpath.size() >= 2 && wpath[0] == L'\\' && wpath[1] == L'\\') {
    throw std::runtime_error("\344\275\240\344\274\274\344\271\216\346\255\243\345\234\250\344\275\277\347\224\250\347\275\221\347\273\234\345\205\261\344\272\253\357\274\232\n\n" +
                             path.string() +
                             "\n\n\344\270\215\346\224\257\346\214\201\347\275\221\347\273\234\345\205\261\344\272\253\357\274\201");
  }
}

std::filesystem::path get_game_path_file() {
  return game::get_appdata_path() / "user" / "game_path.txt";
}

bool is_valid_game_folder(const std::filesystem::path &folder) {
  return std::filesystem::exists(folder / "BlackOps3.exe") ||
         std::filesystem::exists(folder /
                                 "BlackOps3_UnrankedDedicatedServer.exe");
}

std::string find_steam_game_path() {
  constexpr std::string_view DEFAULT_PATH =
      "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Call of Duty Black "
      "Ops III";
  if (is_valid_game_folder(DEFAULT_PATH)) {
    return std::string(DEFAULT_PATH);
  }

  const std::string steam_path = steam::SteamAPI_GetSteamInstallPath();
  if (!steam_path.empty()) {
    const std::filesystem::path steamapps = std::filesystem::path(steam_path) /
                                            "steamapps" / "common" /
                                            "Call of Duty Black Ops III";
    if (is_valid_game_folder(steamapps)) {
      return steamapps.string();
    }

    std::filesystem::path vdf_path =
        std::filesystem::path(steam_path) / "steamapps" / "libraryfolders.vdf";
    std::string vdf_data;
    if (utils::io::read_file(vdf_path.string(), &vdf_data)) {
      std::istringstream stream(vdf_data);
      std::string line;
      while (std::getline(stream, line)) {
        size_t pos = line.find("\"path\"");
        if (pos != std::string::npos) {

          size_t first_quote = line.find('"', pos + 6);
          size_t last_quote = line.rfind('"');
          if (first_quote != std::string::npos && last_quote > first_quote) {

            std::string lib_path =
                line.substr(first_quote + 1, last_quote - first_quote - 1);
            const std::filesystem::path game_folder =
                std::filesystem::path(lib_path) / "steamapps" / "common" /
                "Call of Duty Black Ops III";
            if (is_valid_game_folder(game_folder)) {
              return game_folder.string();
            }
          }
        }
      }
    }
  }

  return {};
}

bool resolve_game_path() {
  const std::filesystem::path path_file = get_game_path_file();

  if (is_valid_game_folder(".")) {
    char cwd[MAX_PATH];
    if (GetCurrentDirectoryA(sizeof(cwd), cwd) != 0u) {
      std::error_code ec;
      std::filesystem::create_directories(path_file.parent_path(), ec);
      utils::io::write_file(path_file.string(), std::string(cwd));
    }
    return true;
  }

  {
    std::string stored_path;
    if (utils::io::read_file(path_file.string(), &stored_path) &&
        !stored_path.empty()) {
      while (!stored_path.empty() &&
             (stored_path.back() == '\n' || stored_path.back() == '\r' ||
              stored_path.back() == ' ')) {
        stored_path.pop_back();
      }

      if (is_valid_game_folder(stored_path)) {
        SetCurrentDirectoryA(stored_path.c_str());
        return true;
      }
    }
  }

  {
    std::string steam_game = find_steam_game_path();
    if (!steam_game.empty()) {
      std::error_code ec;
      std::filesystem::create_directories(path_file.parent_path(), ec);
      utils::io::write_file(path_file.string(), steam_game);
      SetCurrentDirectoryA(steam_game.c_str());
      return true;
    }
  }

  bool path_set = false;

  html_window setup_window("BOIII - \346\270\270\346\210\217\350\256\276\347\275\256", 480, 300,
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU);

  std::mutex setup_folder_mutex;
  std::string setup_folder_result;
  std::atomic<bool> setup_folder_busy{false};
  std::atomic<bool> setup_folder_done{false};

  setup_window.get_html_frame()->register_callback(
      "openFolderPicker",
      [&setup_folder_busy, &setup_folder_done, &setup_folder_mutex,
       &setup_folder_result, &path_set, &setup_window, &path_file](
          const std::vector<html_argument> & /*params*/) -> CComVariant {
        if (setup_folder_busy.exchange(true)) {
          return {"busy"};
        }
        setup_folder_done = false;
        {
          std::scoped_lock lock(setup_folder_mutex);
          setup_folder_result.clear();
        }
        std::thread([&setup_folder_busy, &setup_folder_done,
                     &setup_folder_mutex, &setup_folder_result, &path_set,
                     &setup_window, &path_file]() {
          CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
          std::string selected;
          try {
            IFileOpenDialog *pfd = nullptr;
            HRESULT hr =
                CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                 CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
            if (SUCCEEDED(hr) && pfd) {
              unsigned long opts = 0;
              pfd->GetOptions(&opts);
              pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
              pfd->SetTitle(L"\351\200\211\346\213\251\344\275\240\347\232\204\343\200\212\351\273\221\350\211\262\350\241\214\345\212\250 3\343\200\213\345\256\211\350\243\205\347\233\256\345\275\225");

              hr = pfd->Show(nullptr);
              if (SUCCEEDED(hr)) {
                IShellItem *psi = nullptr;
                if (SUCCEEDED(pfd->GetResult(&psi))) {
                  LPWSTR path_buf = nullptr;
                  if (SUCCEEDED(
                          psi->GetDisplayName(SIGDN_FILESYSPATH, &path_buf)) &&
                      path_buf) {
                    const std::wstring wp(path_buf);
                    const int len =
                        WideCharToMultiByte(CP_UTF8, 0, wp.c_str(), -1, nullptr,
                                            0, nullptr, nullptr);
                    if (len > 0) {
                      selected.resize(len - 1);
                      WideCharToMultiByte(CP_UTF8, 0, wp.c_str(), -1,
                                          selected.data(), len, nullptr,
                                          nullptr);
                    }
                    CoTaskMemFree(path_buf);
                  }
                  psi->Release();
                }
              }
              pfd->Release();
            }
          } catch (...) {
          }

          if (!selected.empty()) {
            if (!is_valid_game_folder(selected)) {
              std::scoped_lock lock(setup_folder_mutex);
              setup_folder_result = "invalid";
            } else {
              std::error_code ec;
              std::filesystem::create_directories(path_file.parent_path(), ec);
              utils::io::write_file(path_file.string(), selected);
              SetCurrentDirectoryA(selected.c_str());
              path_set = true;
              {
                std::scoped_lock lock(setup_folder_mutex);
                setup_folder_result = selected;
              }
              PostMessage(static_cast<HWND>(*setup_window.get_window()),
                          WM_CLOSE, 0, 0);
            }
          } else {
            std::scoped_lock lock(setup_folder_mutex);
            setup_folder_result = "cancelled";
          }
          CoUninitialize();
          setup_folder_done = true;
          setup_folder_busy = false;
        }).detach();
        return {"ok"};
      });

  setup_window.get_html_frame()->register_callback(
      "getFolderPickerResult",
      [&setup_folder_done, &setup_folder_mutex, &setup_folder_result](
          const std::vector<html_argument> & /*params*/) -> CComVariant {
        if (!setup_folder_done.load()) {
          return {"pending"};
        }
        std::scoped_lock lock(setup_folder_mutex);
        return {setup_folder_result.c_str()};
      });

  setup_window.get_html_frame()->load_html(R"html(
<!DOCTYPE html>
<html>
<head>
<meta http-equiv="X-UA-Compatible" content="IE=edge">
<style>
* { margin: 0; padding: 0; box-sizing: border-box; }
body {
	background: #1a1a1a; color: #e0e0e0; font-family: 'Segoe UI', sans-serif;
	display: flex; flex-direction: column; align-items: center; justify-content: center;
	height: 100vh; padding: 30px; user-select: none;
}
.icon { font-size: 42px; margin-bottom: 12px; }
h2 { font-size: 17px; font-weight: 600; margin-bottom: 8px; color: #fff; }
p { font-size: 13px; color: #aaa; text-align: center; line-height: 1.5; margin-bottom: 20px; }
button {
	background: #2d7d2d; color: #fff; border: none; padding: 10px 28px;
	font-size: 14px; border-radius: 4px; cursor: pointer; font-weight: 500;
}
button:hover { background: #359935; }
#status { font-size: 12px; color: #e74c3c; margin-top: 12px; min-height: 18px; }
</style>
</head>
<body>
<div class="icon">&#9888;</div>
<h2>Game Not Found</h2>
<p>Could not locate Black Ops 3 installation.<br>Please select your game folder to continue.</p>
<button id="selectBtn" onclick="doSelect()">Set Game Path</button>
<div id="status"></div>
<script>
function doSelect() {
	var btn = document.getElementById('selectBtn');
	var r = window.external.openFolderPicker();
	if (r === 'busy') return;
	btn.disabled = true;
	document.getElementById('status').innerText = '';
	var poll = setInterval(function() {
		var result = window.external.getFolderPickerResult();
		if (result === 'pending') return;
		clearInterval(poll);
		btn.disabled = false;
		if (result === 'invalid') {
			document.getElementById('status').innerText = 'Selected folder does not contain BlackOps3.exe';
		} else if (result === 'cancelled') {
			document.getElementById('status').innerText = '';
		}
	}, 200);
}
</script>
</body>
</html>
)html");

  window::run();

  return path_set;
}
} // namespace
inline bool initial_update_required() {
  return !utils::io::file_exists(
      launcher::get_launcher_ui_file().generic_wstring());
}

std::wstring quote_process_argument(const std::wstring_view argument) {
  // The engine doesn't run +set or +exec when they're quoted, so only quote
  // what needs it
  if (!argument.empty() &&
      argument.find_first_of(L" \t\"") == std::wstring_view::npos) {
    return std::wstring{argument};
  }

  std::wstring result{L"\""};
  size_t backslashes = 0;

  for (const wchar_t character : argument) {
    if (character == L'\\') {
      ++backslashes;
    } else {
      if (character == L'\"') {
        result.append((backslashes * 2) + 1, L'\\');
        result.push_back(character);
      } else {
        result.append(backslashes, L'\\');
        result.push_back(character);
      }
      backslashes = 0;
    }
  }

  result.append(backslashes * 2, L'\\');
  result.push_back(L'\"');
  return result;
}

bool launch_beta_server_if_needed() {
  if (utils::flags::has_flag("beta")) {
    const utils::nt::library self =
        utils::nt::library::get_by_address(launch_beta_server_if_needed);
    const std::filesystem::path target =
        game::get_game_path() / "versions" / "boiii-beta.exe";
    std::error_code error;
    if (!std::filesystem::equivalent(self.get_path(), target, error)) {
      const bool target_exists = utils::io::file_exists(target);
      const std::optional<std::string> data =
          !utils::flags::has_flag("noupdate") || !target_exists
              ? utils::http::get_data("https://r2.ezz.lol/boiii/beta/boiii.exe")
              : std::nullopt;
      if (data.has_value()) {
        utils::io::create_directory(target.parent_path());
        std::filesystem::path temporary = target;
        temporary += "." + std::to_string(GetCurrentProcessId()) + ".new";
        if (utils::io::write_file_executable(temporary, *data)) {
          if (MoveFileExW(temporary.wstring().c_str(), target.wstring().c_str(),
                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
              0) {
            utils::io::remove_file(temporary);
          }
        }
      }

      if (!utils::io::file_exists(target)) {
        throw std::runtime_error("\344\270\213\350\275\275\346\265\213\350\257\225\347\211\210\346\234\215\345\212\241\347\253\257\347\250\213\345\272\217\345\244\261\350\264\245");
      }

      int argument_count = 0;
      LPWSTR *arguments =
          CommandLineToArgvW(GetCommandLineW(), &argument_count);
      if (arguments == nullptr) {
        throw std::runtime_error("\350\257\273\345\217\226\346\234\215\345\212\241\347\253\257\345\221\275\344\273\244\350\241\214\345\244\261\350\264\245");
      }

      std::wstring command_line = quote_process_argument(target.wstring());
      for (int index = 1; index < argument_count; ++index) {
        command_line.push_back(L' ');
        command_line += quote_process_argument(arguments[index]);
      }
      LocalFree(reinterpret_cast<void *>(arguments));

      STARTUPINFOW startup_info{};
      PROCESS_INFORMATION process_info{};
      startup_info.cb = sizeof(startup_info);
      const DWORD creation_flags =
          utils::flags::has_flag("noconsole") ? 0 : CREATE_NEW_CONSOLE;
      const std::wstring target_path = target.wstring();
      const std::wstring working_directory = game::get_game_path().wstring();

      if (CreateProcessW(target_path.c_str(), command_line.data(), nullptr,
                         nullptr, FALSE, creation_flags, nullptr,
                         working_directory.c_str(), &startup_info,
                         &process_info) == 0) {
        throw std::runtime_error("\345\220\257\345\212\250\346\265\213\350\257\225\347\211\210\346\234\215\345\212\241\347\253\257\347\250\213\345\272\217\345\244\261\350\264\245");
      }

      CloseHandle(process_info.hThread);
      CloseHandle(process_info.hProcess);
      return true;
    }
  }

  return false;
}

int main(int argc, char *argv[]) {
  if (handle_process_runner()) {
    return 0;
  }

  FARPROC entry_point{};
  srand(static_cast<uint32_t>(time(nullptr)) ^
        ~(GetTickCount() * GetCurrentProcessId()));

  if (utils::flags::parse_flags(argc, argv) != 0) {
    return 1;
  }

  enable_dpi_awareness();

  {
    bool premature_shutdown = true;
    const auto _ = gsl_lite::finally([&premature_shutdown] {
      if (premature_shutdown) {
        component_loader::pre_destroy();
      }
    });

    try {
      validate_non_network_share();
      remove_crash_file();

      if (!resolve_game_path()) {
        return 0;
      }

      const std::string client_binary = "BlackOps3.exe"s;
      const std::string server_binary =
          "BlackOps3_UnrankedDedicatedServer.exe"s;

      bool has_client = utils::io::file_exists(client_binary);
      bool has_server = utils::io::file_exists(server_binary);

      while (!has_client && !has_server) {
        if (!resolve_game_path()) {
          return 0;
        }
        has_client = utils::io::file_exists(client_binary);
        has_server = utils::io::file_exists(server_binary);
      }

      const bool is_server =
          utils::flags::has_flag("dedicated") || (!has_client && has_server);

      if (is_server && launch_beta_server_if_needed()) {
        return 0;
      }

      if (!is_server &&
          (initial_update_required() || !launcher::is_game_process_running())) {
        updater::update(initial_update_required());
      }

      if (initial_update_required()) {
        const std::string data_path_str =
            game::get_data_path().generic_string();
        const char *err = utils::string::va(
            "\347\274\272\345\260\221\345\277\205\351\234\200\347\232\204\346\225\260\346\215\256\357\274\210\344\275\215\344\272\216 %s\357\274\211\357\274\233\351\246\226\346\254\241\346\225\260\346\215\256\344\270\213\350\275\275\345\244\261\350\264\245\343\200\202BOIII \351\246\226\346\254\241\345\220\257\345\212\250\346\227\266\351\234\200\350\246\201\350\201\224\347\275\221\343\200\202",
            data_path_str.c_str());
        throw std::runtime_error(err);
      }

      if (!is_server) {
        trigger_high_performance_gpu_switch();
        steam::voice::KeepMixerVolume();

        const bool launch = utils::flags::has_flag("launch");
        if (!launch && !launcher::run()) {
          return 0;
        }

        ensure_compatible_client_binary(client_binary);
      }

      if (!component_loader::activate(is_server)) {
        return 1;
      }

      entry_point = load_process(is_server ? server_binary : client_binary);
      if (entry_point == nullptr) {
        throw std::runtime_error("\346\227\240\346\263\225\345\260\206\347\250\213\345\272\217\345\212\240\350\275\275\345\210\260\345\206\205\345\255\230");
      }

      if (is_server != game::is_server()) {
        throw std::runtime_error(MANUAL_CLIENT_PATCH_MESSAGE);
      }

      if (!is_server && !game::is_client()) {
        throw std::runtime_error(MANUAL_CLIENT_PATCH_MESSAGE);
      }

      patch_imports();

      if (!component_loader::post_load()) {
        return 1;
      }

      premature_shutdown = false;
    } catch (patch_install_cancelled &) {
      return 0;
    } catch (std::exception &e) {
      game::show_error(e.what());
      return 1;
    }
  }

  g_call_tls_callbacks = true;
  return static_cast<int>(entry_point());
}

int __stdcall WinMain(HINSTANCE /*unused*/, HINSTANCE /*unused*/,
                      PSTR /*unused*/, int /*unused*/) {
  return main(__argc, __argv);
}
