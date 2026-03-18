#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <iphlpapi.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "iphlpapi.lib")
#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <iomanip>
#include <random>
#include <chrono>
#include <thread>
#include <filesystem>
#include <cstdlib>

// ANSI color codes
#define RESET       "\033[0m"
#define BOLD        "\033[1m"
#define DIM         "\033[2m"
#define ITALIC      "\033[3m"
#define RED         "\033[31m"
#define GREEN       "\033[32m"
#define YELLOW      "\033[33m"
#define BLUE        "\033[34m"
#define MAGENTA     "\033[35m"
#define CYAN        "\033[36m"

struct NetworkAdapter {
    std::string id;
    std::string description;
    std::string connectionName;
};

void enableAnsiSupport() {
    SetConsoleOutputCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD dwMode = 0;
    GetConsoleMode(hOut, &dwMode);
    dwMode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
    SetConsoleMode(hOut, dwMode);
}

void exitProgram() {
    std::cout << "\n" << DIM << "[...]" << RESET << " Press Enter to exit..." << std::endl;
    std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    std::cin.get();
    exit(0);
}

bool IsElevated() {
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elevation;
        DWORD size = sizeof(TOKEN_ELEVATION);
        if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size)) {
            elevated = elevation.TokenIsElevated;
        }
        CloseHandle(token);
    }
    return elevated;
}

bool RelaunchAsAdmin() {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);

    SHELLEXECUTEINFOA sei = {};
    sei.cbSize       = sizeof(sei);
    sei.lpVerb       = "runas";
    sei.lpFile       = path;
    sei.nShow        = SW_SHOWNORMAL;

    if (!ShellExecuteExA(&sei)) {
        DWORD err = GetLastError();
        if (err == ERROR_CANCELLED) {
            std::cout << YELLOW << "[!]" << RESET << " UAC prompt cancelled by user." << std::endl;
        } else {
            std::cerr << RED << "[!!!]" << RESET
                      << " Failed to relaunch as administrator (error " << err << ")." << std::endl;
        }
        return false;
    }
    return true;
}

std::string generateRandomMac() {
    std::mt19937 rng(std::chrono::steady_clock::now().time_since_epoch().count());
    std::uniform_int_distribution<int> dist(0x00, 0xFF);

    std::ostringstream mac;
    mac << std::hex << std::uppercase << std::setfill('0');
    mac << std::setw(2) << 0x02; // locally administered
    for (int i = 1; i < 6; ++i) {
        mac << std::setw(2) << dist(rng);
    }
    return mac.str();
}

std::string regQueryString(HKEY hKey, const std::string& valueName) {
    char buffer[512];
    DWORD bufferSize = sizeof(buffer);
    DWORD type = REG_SZ;
    if (RegQueryValueExA(hKey, valueName.c_str(), nullptr, &type, (LPBYTE)buffer, &bufferSize) == ERROR_SUCCESS) {
        return std::string(buffer);
    }
    return "";
}

std::vector<NetworkAdapter> listNetworkAdapters() {
    std::vector<NetworkAdapter> adapters;
    const std::string classKeyPath = "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}";

    HKEY classKey;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, classKeyPath.c_str(), 0, KEY_READ, &classKey) != ERROR_SUCCESS) {
        throw std::runtime_error("Could not open network class registry key.");
    }

    for (int i = 0; ; ++i) {
        std::ostringstream subkeyName;
        subkeyName << std::setfill('0') << std::setw(4) << i;

        HKEY adapterKey;
        if (RegOpenKeyExA(classKey, subkeyName.str().c_str(), 0, KEY_READ, &adapterKey) != ERROR_SUCCESS) {
            break;
        }

        std::string driverDesc = regQueryString(adapterKey, "DriverDesc");
        std::string netCfgId   = regQueryString(adapterKey, "NetCfgInstanceID");

        if (!driverDesc.empty() && !netCfgId.empty()) {
            std::string connNamePath =
                "SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\" +
                netCfgId + "\\Connection";

            std::string connectionName = driverDesc; // fallback
            HKEY connKey;
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, connNamePath.c_str(), 0, KEY_READ, &connKey) == ERROR_SUCCESS) {
                std::string name = regQueryString(connKey, "Name");
                if (!name.empty()) connectionName = name;
                RegCloseKey(connKey);
            } else {
                std::cout << YELLOW << "[!]" << RESET
                          << " Could not find friendly name for '" << driverDesc
                          << "' (ID: " << subkeyName.str() << "). Using DriverDesc as fallback." << std::endl;
            }

            std::string lower = driverDesc;
            for (auto& c : lower) c = tolower(c);

            bool skip = false;
            for (const auto& kw : {"virtual", "loopback", "bluetooth", "wan miniport", "tap-windows", "pseudo"}) {
                if (lower.find(kw) != std::string::npos) { skip = true; break; }
            }

            if (!skip) {
                adapters.push_back({ subkeyName.str(), driverDesc, connectionName });
            }
        }

        RegCloseKey(adapterKey);
    }

    RegCloseKey(classKey);
    return adapters;
}

void changeMacAddress(const std::string& adapterId, const std::string& macAddress) {
    std::string path =
        "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}\\" + adapterId;

    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_WRITE, &key) != ERROR_SUCCESS) {
        throw std::runtime_error("Failed to open registry key for writing.");
    }



    LONG result = RegSetValueExA(key, "NetworkAddress", 0, REG_SZ,
        (const BYTE*)macAddress.c_str(), (DWORD)(macAddress.size() + 1));
    RegCloseKey(key);

    if (result != ERROR_SUCCESS) {
        throw std::runtime_error("Failed to write NetworkAddress to registry.");
    }
}

void restartNetworkAdapter(const std::string& connectionName) {


    std::string disableCmd = "netsh interface set interface \"" + connectionName + "\" admin=disable";
    int ret = system(disableCmd.c_str());
    if (ret != 0) {
        throw std::runtime_error("Failed to disable network adapter.");
    }

    std::this_thread::sleep_for(std::chrono::seconds(2));



    std::string enableCmd = "netsh interface set interface \"" + connectionName + "\" admin=enable";
    ret = system(enableCmd.c_str());
    if (ret != 0) {
        throw std::runtime_error("Failed to enable network adapter.");
    }
}

// Format a raw 6-byte MAC into XX:XX:XX:XX:XX:XX display string
std::string formatMacDisplay(const BYTE* bytes) {
    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ss << ":";
        ss << std::setw(2) << (int)bytes[i];
    }
    return ss.str();
}

// Format the raw registry/spoof string (no dashes/colons) into XX:XX:XX:XX:XX:XX
std::string formatMacString(const std::string& raw) {
    if (raw.size() < 12) return raw;
    std::string out;
    for (int i = 0; i < 12; i += 2) {
        if (i > 0) out += ":";
        out += raw.substr(i, 2);
    }
    return out;
}

std::string getCurrentMac(const std::string& adapterId) {
    std::string regPath =
        "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}\\" + adapterId;
    HKEY key;
    std::string netCfgId;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, regPath.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS) {
        netCfgId = regQueryString(key, "NetCfgInstanceID");
        RegCloseKey(key);
    }
    if (netCfgId.empty()) return "(unknown)";

    // Walk GetAdaptersInfo looking for a matching AdapterName (which is the GUID)
    ULONG bufLen = 15000;
    std::vector<BYTE> buf(bufLen);
    if (GetAdaptersInfo(reinterpret_cast<IP_ADAPTER_INFO*>(buf.data()), &bufLen) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
    }
    if (GetAdaptersInfo(reinterpret_cast<IP_ADAPTER_INFO*>(buf.data()), &bufLen) == NO_ERROR) {
        IP_ADAPTER_INFO* adapter = reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());
        while (adapter) {
            // AdapterName is the GUID string e.g. "{xxxx-...}"
            std::string adapterGuid = adapter->AdapterName;
            // netCfgId may or may not have braces â€” normalise both to upper no-brace
            auto strip = [](std::string s) {
                if (!s.empty() && s.front() == '{') s = s.substr(1);
                if (!s.empty() && s.back()  == '}') s = s.substr(0, s.size() - 1);
                for (auto& c : s) c = toupper(c);
                return s;
            };
            if (strip(adapterGuid) == strip(netCfgId)) {
                return formatMacDisplay(adapter->Address);
            }
            adapter = adapter->Next;
        }
    }
    return "(could not read)";
}

void runMacSpoofing() {
    try {
        auto adapters = listNetworkAdapters();
        if (adapters.empty()) {
            std::cerr << RED << "[!!!]" << RESET << " Error spoofing MAC address." << std::endl;
            return;
        }

        std::cout << "\n" << BLUE << "[i]" << RESET << " Available network adapters:\n";
        for (size_t i = 0; i < adapters.size(); ++i) {
            std::string currentMac = getCurrentMac(adapters[i].id);
            std::cout << "  [" << (i + 1) << "] " << adapters[i].description
                      << " (" << adapters[i].connectionName << ")"
                      << " - MAC: " << YELLOW << currentMac << RESET << "\n";
        }

        NetworkAdapter* selected = nullptr;
        while (true) {
            std::cout << "\n" << CYAN << "[?]" << RESET << " Enter the number of the adapter to change: ";
            std::string input;
            std::getline(std::cin, input);
            try {
                int num = std::stoi(input);
                if (num >= 1 && num <= (int)adapters.size()) {
                    selected = &adapters[num - 1];
                    break;
                }
            } catch (...) {}
            std::cout << RED << "[!]" << RESET << " Invalid selection. Please enter a number from the list." << std::endl;
        }

        std::string oldMac = getCurrentMac(selected->id);
        std::string randomMac = generateRandomMac();
        changeMacAddress(selected->id, randomMac);
        restartNetworkAdapter(selected->connectionName);
        std::cout << GREEN << "[v]" << RESET << " MAC address spoofed successfully." << std::endl;
        std::cout << "Original MAC: " << YELLOW << oldMac << RESET << std::endl;
        std::cout << "New MAC: " << YELLOW << getCurrentMac(selected->id) << RESET << std::endl;
    } catch (const std::exception&) {
        std::cerr << RED << "[!!!]" << RESET << " Error spoofing MAC address." << std::endl;
    }
}

typedef struct sqlite3 sqlite3;
typedef int  (__cdecl* pfn_sqlite3_open)(const char*, sqlite3**);
typedef int  (__cdecl* pfn_sqlite3_close)(sqlite3*);
typedef int  (__cdecl* pfn_sqlite3_exec)(sqlite3*, const char*, int(*)(void*,int,char**,char**), void*, char**);
typedef void (__cdecl* pfn_sqlite3_free)(void*);
typedef int  (__cdecl* pfn_sqlite3_changes)(sqlite3*);
typedef const char* (__cdecl* pfn_sqlite3_errmsg)(sqlite3*);

struct SqliteDynApi {
    HMODULE hmod = nullptr;
    pfn_sqlite3_open open = nullptr;
    pfn_sqlite3_close close = nullptr;
    pfn_sqlite3_exec exec = nullptr;
    pfn_sqlite3_free free_fn = nullptr;
    pfn_sqlite3_changes changes = nullptr;
    pfn_sqlite3_errmsg errmsg = nullptr;
};
static thread_local std::string g_lastCookieError;

static SqliteDynApi loadSqliteDynApi() {
    SqliteDynApi api;
    auto bindSymbols = [&](HMODULE mod) -> bool {
        api.hmod = mod;
        api.open    = reinterpret_cast<pfn_sqlite3_open>(GetProcAddress(api.hmod, "sqlite3_open"));
        api.close   = reinterpret_cast<pfn_sqlite3_close>(GetProcAddress(api.hmod, "sqlite3_close"));
        api.exec    = reinterpret_cast<pfn_sqlite3_exec>(GetProcAddress(api.hmod, "sqlite3_exec"));
        api.free_fn = reinterpret_cast<pfn_sqlite3_free>(GetProcAddress(api.hmod, "sqlite3_free"));
        api.changes = reinterpret_cast<pfn_sqlite3_changes>(GetProcAddress(api.hmod, "sqlite3_changes"));
        api.errmsg  = reinterpret_cast<pfn_sqlite3_errmsg>(GetProcAddress(api.hmod, "sqlite3_errmsg"));
        return api.open && api.close && api.exec && api.free_fn && api.changes && api.errmsg;
    };

    const char* directDlls[] = { "winsqlite3.dll", "sqlite3.dll", "mozsqlite3.dll" };
    for (const char* dll : directDlls) {
        HMODULE mod = LoadLibraryA(dll);
        if (mod && bindSymbols(mod)) return api;
        if (mod) FreeLibrary(mod);
    }

    std::vector<std::filesystem::path> roots;
    if (const char* p = std::getenv("LOCALAPPDATA")) {
        roots.emplace_back(std::string(p) + "\\Google\\Chrome\\Application");
        roots.emplace_back(std::string(p) + "\\Microsoft\\Edge\\Application");
        roots.emplace_back(std::string(p) + "\\Mozilla Firefox");
    }
    if (const char* p = std::getenv("ProgramFiles")) {
        roots.emplace_back(std::string(p) + "\\Google\\Chrome\\Application");
        roots.emplace_back(std::string(p) + "\\Microsoft\\Edge\\Application");
        roots.emplace_back(std::string(p) + "\\Mozilla Firefox");
    }
    if (const char* p = std::getenv("ProgramFiles(x86)")) {
        roots.emplace_back(std::string(p) + "\\Google\\Chrome\\Application");
        roots.emplace_back(std::string(p) + "\\Microsoft\\Edge\\Application");
        roots.emplace_back(std::string(p) + "\\Mozilla Firefox");
    }

    for (const auto& root : roots) {
        if (!std::filesystem::exists(root)) continue;
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
             it != std::filesystem::recursive_directory_iterator(); ++it) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            std::string fname = it->path().filename().string();
            if (fname != "sqlite3.dll" && fname != "mozsqlite3.dll") continue;
            HMODULE mod = LoadLibraryA(it->path().string().c_str());
            if (!mod) continue;
            if (bindSymbols(mod)) return api;
            FreeLibrary(mod);
        }
    }

    return {};
}

static std::vector<std::filesystem::path> findFiles(
    const std::filesystem::path& root,
    const std::string& filename)
{
    std::vector<std::filesystem::path> results;
    if (!std::filesystem::exists(root)) return results;
    std::error_code ec;
    for (auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (entry.is_regular_file(ec) &&
            entry.path().filename().string() == filename)
            results.push_back(entry.path());
    }
    return results;
}

static int deleteRobloxRows(const std::filesystem::path& dbPath, bool chromium) {
    static const int SQLITE_OK = 0;
    static SqliteDynApi sq = loadSqliteDynApi();
    g_lastCookieError.clear();
    if (!sq.hmod) {
        g_lastCookieError = "SQLite runtime not found (winsqlite3/sqlite3/mozsqlite3).";
        return -1;
    }

    std::filesystem::path tmp = dbPath.string() + ".vels_tmp";

    std::error_code ec;
    std::filesystem::copy_file(dbPath, tmp,
        std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        g_lastCookieError = "copy_file failed: " + ec.message();
        return -1;
    }

    sqlite3* db = nullptr;
    if (sq.open(tmp.string().c_str(), &db) != SQLITE_OK) {
        if (db && sq.errmsg) g_lastCookieError = std::string("sqlite3_open failed: ") + sq.errmsg(db);
        else g_lastCookieError = "sqlite3_open failed";
        if (db) sq.close(db);
        std::filesystem::remove(tmp, ec);
        return -1;
    }

    // Disable WAL so we don't end up with extra journal files on the copy
    sq.exec(db, "PRAGMA journal_mode=DELETE;", nullptr, nullptr, nullptr);

    const char* sql = chromium
        ? "DELETE FROM cookies "
          "WHERE host_key = 'roblox.com' "
          "   OR host_key = '.roblox.com' "
          "   OR host_key LIKE '%.roblox.com';"
        : "DELETE FROM moz_cookies "
          "WHERE host = 'roblox.com' "
          "   OR host = '.roblox.com' "
          "   OR host LIKE '%.roblox.com' "
          "   OR baseDomain = 'roblox.com';";

    char* errMsg = nullptr;
    int rc = sq.exec(db, sql, nullptr, nullptr, &errMsg);
    if (!chromium && rc != SQLITE_OK && errMsg && std::string(errMsg).find("no such column: baseDomain") != std::string::npos) {
        sq.free_fn(errMsg);
        errMsg = nullptr;
        const char* ffFallbackSql =
            "DELETE FROM moz_cookies "
            "WHERE host = 'roblox.com' "
            "   OR host = '.roblox.com' "
            "   OR host LIKE '%.roblox.com';";
        rc = sq.exec(db, ffFallbackSql, nullptr, nullptr, &errMsg);
    }
    if (errMsg) sq.free_fn(errMsg);

    int rows = -1;
    if (rc == SQLITE_OK) {
        rows = sq.changes(db);
    } else {
        if (sq.errmsg) g_lastCookieError = std::string("sqlite3_exec failed: ") + sq.errmsg(db);
        else g_lastCookieError = "sqlite3_exec failed";
    }

    sq.close(db);

    if (rows >= 0) {
        // Swap cleaned copy over original
        std::filesystem::rename(tmp, dbPath, ec);
        if (ec) {
            std::filesystem::copy_file(tmp, dbPath,
                std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmp, ec);
            if (ec && g_lastCookieError.empty()) g_lastCookieError = "copy back failed: " + ec.message();
        }
        // Remove WAL/SHM so browser can't replay old roblox rows
        std::error_code ignored;
        std::filesystem::remove(dbPath.string() + "-wal", ignored);
        std::filesystem::remove(dbPath.string() + "-shm", ignored);
    } else {
        std::filesystem::remove(tmp, ec);
    }

    return rows;
}

void clearBrowserCookies(const std::string& localAppData, const std::string& appData) {
    std::cout << "\n" << BOLD << MAGENTA << "--- Browser Cookie Clearing (roblox.com only) ---" << RESET << "\n\n";
    std::cout << CYAN << "[?]" << RESET << " Do you want to clear roblox.com cookies from browsers? (y/n): ";

    std::string choice;
    std::getline(std::cin, choice);
    if (choice != "y" && choice != "Y") {
        std::cout << BLUE << "[i]" << RESET << " Skipping browser cookie clearing." << std::endl;
        return;
    }

    std::system("taskkill /F /T /IM chrome.exe /IM msedge.exe /IM firefox.exe /IM opera.exe /IM opera_gx.exe /IM crashpad_handler.exe >nul 2>&1");

    // ------------------------------------------------------------------
    // Chromium-based browsers
    // ------------------------------------------------------------------
    struct ChromiumBrowser { std::string name, profileRoot; };
    std::vector<ChromiumBrowser> chromiumBrowsers = {
        { "Google Chrome",  localAppData + "\\Google\\Chrome\\User Data" },
        { "Microsoft Edge", localAppData + "\\Microsoft\\Edge\\User Data" },
        { "Opera GX",       appData      + "\\Opera Software\\Opera GX Stable" },
        { "Opera",          appData      + "\\Opera Software\\Opera Stable"    },
    };

    for (auto& browser : chromiumBrowsers) {
        if (!std::filesystem::exists(browser.profileRoot)) {
            continue;
        }

        auto cookieFiles = findFiles(browser.profileRoot, "Cookies");
        if (cookieFiles.empty()) {
            std::cout << YELLOW << "[!]" << RESET << " " << browser.name << ": no Cookies DB found." << std::endl;
            continue;
        }

        int totalRows = 0, totalFailed = 0;
        for (auto& cf : cookieFiles) {
            int r = deleteRobloxRows(cf, true);
            if (r >= 0) totalRows += r;
            else {
                ++totalFailed;
                std::cout << DIM << "    - " << cf.string() << " :: "
                          << (g_lastCookieError.empty() ? "unknown error" : g_lastCookieError)
                          << RESET << std::endl;
            }
        }

        if (totalFailed == 0)
            std::cout << GREEN << "[v]" << RESET << " " << browser.name
                      << ": roblox.com cookies cleared."
                      << std::endl;
        else
            std::cout << RED << "[!!!]" << RESET << " " << browser.name
                      << ": " << totalFailed << " profile(s) failed â€” close the browser and try again." << std::endl;
    }

    // ------------------------------------------------------------------
    // Firefox
    // ------------------------------------------------------------------
    std::filesystem::path ffProfiles(appData + "\\Mozilla\\Firefox\\Profiles");
    if (!std::filesystem::exists(ffProfiles)) {
    } else {
        auto cookieFiles = findFiles(ffProfiles, "cookies.sqlite");
        if (cookieFiles.empty()) {
            std::cout << YELLOW << "[!]" << RESET << " Firefox: no cookies.sqlite found." << std::endl;
        } else {
            int totalRows = 0, totalFailed = 0;
            for (auto& cf : cookieFiles) {
                int r = deleteRobloxRows(cf, false);
                if (r >= 0) totalRows += r;
                else {
                    ++totalFailed;
                    std::cout << DIM << "    - " << cf.string() << " :: "
                              << (g_lastCookieError.empty() ? "unknown error" : g_lastCookieError)
                              << RESET << std::endl;
                }
            }
            if (totalFailed == 0)
                std::cout << GREEN << "[v]" << RESET << " Firefox: roblox.com cookies cleared." << std::endl;
            else
                std::cout << RED << "[!!!]" << RESET
                          << " Firefox: " << totalFailed << " profile(s) failed â€” close Firefox and try again." << std::endl;
        }
    }
}




int main(int argc, char* argv[]) {
    enableAnsiSupport();

    if (!IsElevated()) {
        std::cout << YELLOW << "[!]" << RESET
                  << " Administrator privileges required. Requesting elevation..." << std::endl;
        if (RelaunchAsAdmin()) {
            std::cout << BLUE << "[i]" << RESET
                      << " Elevated window opened. This window will now close." << std::endl;
        }
        return 0;
    }

    std::cout << BLUE << "[i]" << RESET
              << " Running with administrator privileges.\n" << std::endl;

    CONSOLE_SCREEN_BUFFER_INFO csbi;
    int termWidth = 80;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
        termWidth = csbi.srWindow.Right - csbi.srWindow.Left + 1;
    }

    const std::string title = "vels spoofer v1.0 | vel";
    int titleDisplayLen = (int)title.size() + 4;
    if (titleDisplayLen < termWidth) {
        int padding = (termWidth - titleDisplayLen) / 2;
        std::cout << std::string(padding, ' ') << BLUE << "[?]" << RESET << " " << title << "\n\n";
    } else {
        std::cout << BLUE << "[?]" << RESET << " " << title << "\n\n";
    }

    // --- Roblox Cookie Deletion ---
    std::cout << "\n" << BOLD << MAGENTA << "--- Roblox Cookie Deletion ---" << RESET << "\n\n";

    char* userProfile  = getenv("USERPROFILE");
    char* localAppData = getenv("LOCALAPPDATA");
    char* appData      = getenv("APPDATA");

    if (!userProfile || !localAppData || !appData) {
        std::cout << RED << "[!!!]" << RESET << " Could not get required environment variables." << std::endl;
        exitProgram();
        return 1;
    }

    std::string cookiePath = std::string(userProfile) +
        "\\AppData\\Local\\Roblox\\LocalStorage\\RobloxCookies.dat";

    if (!std::filesystem::exists(cookiePath)) {
        std::cout << RED << "[!!!]" << RESET << " Roblox cookie file not found at " << cookiePath << "!" << std::endl;
    } else {
        std::error_code ec;
        std::filesystem::remove(cookiePath, ec);
        if (ec) {
            std::cout << RED << "[!!!]" << RESET << " Failed to delete Roblox cookie file! Err: " << ec.message() << std::endl;
        } else {
            std::cout << GREEN << "[v]" << RESET << " Roblox cookie file has been deleted!" << std::endl;
        }
    }

    // --- Browser Cookie Clearing ---
    clearBrowserCookies(localAppData, appData);

    // --- MAC Address Spoofing ---
    std::cout << "\n" << BOLD << MAGENTA << "--- MAC Address Spoofing ---" << RESET << "\n\n";
    std::cout << CYAN << "[?]" << RESET << " Do you want to attempt to change your MAC address? (y/n): ";

    std::string choice;
    std::getline(std::cin, choice);

    if (choice == "y" || choice == "Y") {
        runMacSpoofing();
    } else {
        std::cout << BLUE << "[i]" << RESET << " Skipping MAC address change." << std::endl;
    }

    exitProgram();
    return 0;
}

