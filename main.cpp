#define WIN32_LEAN_AND_MEAN
#include "loopback_ui.h"

#include <windows.h>
#include <shellapi.h>
#include <appmodel.h>

#include <vector>
#include <winhttp.h>
#include <algorithm>
#include <charconv>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <thread>
#include "utf8.h"

namespace {
using nlohmann::json;
namespace fs = std::filesystem;

constexpr std::string_view kOriginPrefix = "http://127.0.0.1:";
constexpr std::string_view kDataDirFlag = "--user-data-dir=";
constexpr auto kPackageFamily = L"OpenAI.Codex_2p2nqsd0c76g0";

json Error(const std::string &code) { return {{"status", "error"}, {"error", code}}; }

bool Ok(const json &result) { return result.value("status", "") == "ok"; }

INTERNET_PORT LocalPort(const std::string &origin) {
    if (origin.compare(0, kOriginPrefix.size(), kOriginPrefix) != 0)
        throw std::runtime_error("expected a loopback API address");
    const auto start = origin.data() + kOriginPrefix.size();
    const auto end = origin.data() + origin.size();
    INTERNET_PORT port = 0;
    const auto parsed = std::from_chars(start, end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !port)
        throw std::runtime_error("invalid API port");
    return port;
}

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() {
        if (value)
            WinHttpCloseHandle(value);
    }
};

class GhostApi {
  public:
    GhostApi(INTERNET_PORT port, const std::string &token)
        : port_(port), headers_(L"Content-Type: application/json\r\nX-Ghost-Plugin-Token: ") {
        if (token.empty() || token.size() > 128 ||
            token.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz{}-") !=
                std::string::npos)
            throw std::runtime_error("invalid plugin token");
        headers_ += StringToWChar(token) + L"\r\n";
    }

    json Call(const wchar_t *operation, const json *payload = nullptr) const {
        const std::wstring path = std::wstring(L"/api/plugin/v1/") + operation;
        std::string body = payload ? payload->dump() : "";
        const auto bytes = static_cast<DWORD>(body.size());
        const HttpHandle session{WinHttpOpen(L"Ghost ChatGPT Launcher", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
        if (!session.value || !WinHttpSetTimeouts(session.value, 2000, 2000, 4000, 42000))
            throw std::runtime_error("HTTP session unavailable");
        const HttpHandle connection{WinHttpConnect(session.value, L"127.0.0.1", port_, 0)};
        if (!connection.value)
            throw std::runtime_error("HTTP connection unavailable");
        const HttpHandle request{WinHttpOpenRequest(connection.value, payload ? L"POST" : L"GET",
                                                    path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                    WINHTTP_DEFAULT_ACCEPT_TYPES, 0)};
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!request.value ||
            !WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
            !WinHttpSendRequest(request.value, headers_.c_str(), static_cast<DWORD>(headers_.size()),
                                body.data(), bytes, bytes, 0) ||
            !WinHttpReceiveResponse(request.value, nullptr))
            throw std::runtime_error("Ghost API is unavailable");

        DWORD status = 0;
        DWORD size = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
            throw std::runtime_error("missing Ghost API response status");
        if (status == 401 || status == 403)
            return Error("permission_denied");
        if (status == 429)
            return Error("rate_limited");
        if (status != 200)
            return Error("host_http_" + std::to_string(status));
        std::string response;
        char chunk[4096];
        for (;;) {
            DWORD read = 0;
            if (!WinHttpReadData(request.value, chunk, sizeof(chunk), &read) ||
                response.size() + read > 16 * 1024 * 1024)
                throw std::runtime_error("invalid Ghost API response size");
            if (!read)
                break;
            response.append(chunk, read);
        }
        return json::parse(response);
    }

  private:
    INTERNET_PORT port_;
    std::wstring headers_;
};

bool EqualPath(const fs::path &left, const fs::path &right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool IsControl(unsigned char c) { return c < 32 || c == 127; }

fs::path LocalPath(const std::string &input) {
    if (input.empty() || input.size() > 3000 || input.find_first_of("\"<>|?*") != std::string::npos ||
        std::any_of(input.begin(), input.end(), IsControl))
        return {};
    fs::path path(StringToWChar(input));
    path.make_preferred();
    const auto drive = path.root_name().native();
    if (drive.size() != 2 || drive[1] != L':' || !path.is_absolute() ||
        path.relative_path().native().find(L':') != std::wstring::npos)
        return {};
    for (const auto &component : path.relative_path()) {
        const auto &name = component.native();
        if (!name.empty() && name != L"." && name != L".." && (name.back() == L' ' || name.back() == L'.'))
            return {};
    }
    path = path.lexically_normal();
    if (!path.has_filename())
        path = path.parent_path();
    return path;
}

fs::path ComparablePath(const fs::path &path) {
    if (path.empty())
        return {};
    std::error_code error;
    auto canonical = fs::weakly_canonical(path, error);
    return error ? path : canonical;
}

std::string DataDirectory(const json &target) {
    const std::wstring command = L"ChatGPT.exe " + StringToWChar(target.at("args").get<std::string>());
    int count = 0;
    const auto argv = CommandLineToArgvW(command.c_str(), &count);
    if (!argv)
        return {};
    std::string directory;
    if (count == 2) {
        const std::string arg = WCharToString(argv[1]);
        if (arg.compare(0, kDataDirFlag.size(), kDataDirFlag) == 0)
            directory = arg.substr(kDataDirFlag.size());
    }
    LocalFree(argv);
    return directory;
}

bool IsChatGPT(const fs::path &path) { return EqualPath(path.filename(), L"ChatGPT.exe"); }

fs::path RegisteredApp() {
    UINT32 count = 0, chars = 0;
    if (GetPackagesByPackageFamily(kPackageFamily, &count, nullptr, &chars, nullptr) != ERROR_INSUFFICIENT_BUFFER ||
        !count || count > 128 || chars > 65536)
        return {};
    std::vector<PWSTR> names(count);
    std::vector<wchar_t> buffer(chars);
    if (GetPackagesByPackageFamily(kPackageFamily, &count, names.data(), &chars, buffer.data()) != ERROR_SUCCESS)
        return {};
    fs::path best;
    UINT64 version = 0;
    for (UINT32 i = 0; i < count; ++i) {
        UINT32 size = 0;
        if (PackageIdFromFullName(names[i], 0, &size, nullptr) != ERROR_INSUFFICIENT_BUFFER)
            continue;
        std::vector<BYTE> data(size);
        if (PackageIdFromFullName(names[i], 0, &size, data.data()) != ERROR_SUCCESS)
            continue;
        const auto *id = reinterpret_cast<PACKAGE_ID *>(data.data());
        if (id->resourceId && id->resourceId[0])
            continue;
        if (id->version.Version < version)
            continue;
        UINT32 n = 0;
        if (GetPackagePathByFullName(names[i], &n, nullptr) != ERROR_INSUFFICIENT_BUFFER)
            continue;
        std::vector<wchar_t> path(n);
        if (GetPackagePathByFullName(names[i], &n, path.data()) != ERROR_SUCCESS)
            continue;
        auto file = fs::path(path.data()) / L"app" / L"ChatGPT.exe";
        // WindowsApps may deny directory traversal to a low-integrity plugin.
        // The package registration itself still identifies the install path.
        const auto attrs = GetFileAttributesW(file.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_ACCESS_DENIED)
            continue;
        best = file;
        version = id->version.Version;
    }
    return best;
}

fs::path FindChatGPT() {
    auto app = RegisteredApp();
    if (!app.empty())
        return app;
    for (const auto *root : {L"LOCALAPPDATA", L"ProgramFiles"}) {
        wchar_t base[32768];
        const auto n = GetEnvironmentVariableW(root, base, static_cast<DWORD>(std::size(base)));
        if (!n || n >= std::size(base))
            continue;
        for (const auto *sub : {LR"(Programs\ChatGPT)", L"ChatGPT", LR"(Programs\Codex)", L"Codex"}) {
            auto file = fs::path(base) / sub / L"ChatGPT.exe";
            std::error_code ec;
            if (fs::is_regular_file(file, ec))
                return file;
        }
    }
    return {};
}

fs::path EnvironmentPath(const wchar_t *name) {
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n && n < std::size(buf) ? LocalPath(WCharToString(buf)) : fs::path{};
}

// Inspect the spelling Ghost will launch, not its canonical destination. A junction
// can be an ancestor even when the profile itself has not yet been created.
std::string DirectoryError(const fs::path &path) {
    auto prefix = path.root_path();
    for (const auto &part : path.relative_path()) {
        prefix /= part;
        const DWORD attrs = GetFileAttributesW(prefix.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                return {}; // First launch: a missing suffix is expected.
            return "profile_unavailable";
        }
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY))
            return "profile_unavailable";
        if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
            // Cloud placeholders need not redirect names. Check the tag on the
            // entry itself so dangling links are rejected too.
            WIN32_FIND_DATAW entry{};
            const HANDLE find = FindFirstFileW(prefix.c_str(), &entry);
            if (find == INVALID_HANDLE_VALUE)
                return "profile_unavailable";
            FindClose(find);
            if (IsReparseTagNameSurrogate(entry.dwReserved0))
                return "profile_redirected";
        }
    }
    return {};
}

std::string ProfileError(const fs::path &path) {
    const auto error = DirectoryError(path);
    if (!error.empty())
        return error;

    // A legacy Roaming profile may be a normal folder in the plugin's view
    // but a junction in the packaged app's LocalCache view. Compare components
    // so e.g. Roaming-old and a direct USERPROFILE path are not redirected.
    const auto roaming = EnvironmentPath(L"APPDATA");
    if (roaming.empty())
        return {};
    auto it = path.begin();
    for (const auto &part : roaming) {
        if (it == path.end() || !EqualPath(*it, part))
            return {};
        ++it;
    }
    const auto local = EnvironmentPath(L"LOCALAPPDATA");
    if (local.empty())
        return "profile_unavailable";
    auto cache = local / L"Packages" / kPackageFamily / L"LocalCache" / L"Roaming";
    for (; it != path.end(); ++it)
        cache /= *it;
    return DirectoryError(cache);
}

// The packaged ChatGPT app redirects %APPDATA% writes into
// %LOCALAPPDATA%\Packages\OpenAI.Codex_2p2nqsd0c76g0\LocalCache\Roaming. That deep path makes
// Skydive's task database (<profile>\skydive\tasks\com.openai.skydive.<64 hex>\<64 hex>\primary.sqlite3)
// longer than MAX_PATH (260), so the database can never be created and Skydive reports
// "Couldn't load saved tasks" / voice stays unavailable. Keep new profiles under %USERPROFILE%.
std::string NextDirectory(const json &profiles) {
    const auto base = EnvironmentPath(L"USERPROFILE");
    if (base.empty() || !ProfileError(base).empty() || GetFileAttributesW(base.c_str()) == INVALID_FILE_ATTRIBUTES)
        return {};
    // Reserve directories of saved instances even before their first launch.
    for (size_t i = 2; i <= 9999; ++i) {
        const auto candidate = base / (L"Codex-Account" + std::to_wstring(i));
        std::error_code ec;
        auto info = fs::symlink_status(candidate, ec);
        if (info.type() != fs::file_type::not_found) {
            if (ec)
                return {};
            continue;
        }
        bool reserved = false;
        for (const auto &t : profiles) {
            if (EqualPath(candidate, LocalPath(t.at("dataDir").get<std::string>()))) {
                reserved = true;
                break;
            }
        }
        if (!reserved)
            return ProfileError(candidate).empty() ? WCharToString(candidate.c_str()) : std::string{};
    }
    return {};
}

json Inventory(const GhostApi &api) {
    // Standard plugins see only their own targets. No host-card discovery is needed.
    const auto owned = api.Call(L"targets/list");
    if (!Ok(owned))
        return owned;
    const auto upstream = api.Call(L"upstream/list");
    if (!Ok(upstream))
        return upstream;
    json managed = json::array(), nodes = json::array();
    const auto app = FindChatGPT();
    for (const auto &t : owned.at("targets")) {
        const auto dir = DataDirectory(t);
        const auto home = t.at("env").value("CODEX_HOME", "");
        const auto folder = LocalPath(dir);
        const auto homePath = LocalPath(home);
        std::string error = "profile_mismatch";
        if (folder.has_relative_path() && EqualPath(folder, homePath)) {
            error = ProfileError(folder);
            if (error.empty() && folder != homePath)
                error = ProfileError(homePath);
        }
        managed.push_back({{"targetId", t.at("targetId")},
                           {"name", t.at("name")},
                           {"dataDir", dir},
                           {"running", t.at("status") == "running"},
                           {"proxyNodeId", t.at("proxyNodeId")},
                           {"isolated", error.empty()},
                           {"profileError", error}});
    }
    for (const auto &n : upstream.at("nodes")) {
        const auto id = n.at("id").get<std::string>();
        if (!id.empty() && id != "direct" && id != "default")
            nodes.push_back({{"id", id}, {"name", n.at("name")}});
    }
    return {{"status", "ok"},
            {"profiles", managed},
            {"nodes", nodes},
            {"appPath", WCharToString(app.c_str())},
            {"suggested", NextDirectory(managed)}};
}

json Change(const GhostApi &api, const json &req, const json &state, bool create) {
    std::string name = req.at("name").get<std::string>();
    if (name.size() > 180 || name.find_first_not_of(" \t") == std::string::npos ||
        std::any_of(name.begin(), name.end(), IsControl))
        return Error("invalid_name");
    const std::string node = req.at("proxyNodeId");
    const auto &nodes = state.at("nodes");
    if (node != "direct" &&
        std::none_of(nodes.begin(), nodes.end(), [&](const json &n) { return n.at("id") == node; }))
        return Error("select_node");
    json body = {{"name", name}, {"proxyNodeId", node}, {"dnsMode", node == "direct" ? "system" : "dot"}};
    for (const auto &item : state.at("profiles")) {
        if (!create && item.at("targetId") == req.at("targetId"))
            continue;
        if (EqualPath(StringToWChar(name), StringToWChar(item.at("name").get<std::string>())))
            return Error("duplicate_name");
    }
    if (!create) {
        body["targetId"] = req.at("targetId");
        return api.Call(L"targets/update", &body);
    }
    std::string app = state.at("appPath");
    if (app.empty()) {
        const auto selected = LocalPath(req.value("appPath", ""));
        std::error_code ec;
        if (!IsChatGPT(selected) || !fs::is_regular_file(selected, ec))
            return Error("missing_app");
        app = WCharToString(selected.c_str());
    }
    const std::string dir = state.at("suggested");
    if (dir.empty())
        return Error("directory_unavailable");
    if (dir != req.at("dataDir"))
        return Error("directory_changed");
    body["exePath"] = app;
    body["args"] = json::array({std::string(kDataDirFlag) + dir});
    body["env"] = {{"CODEX_HOME", dir}};
    return api.Call(L"targets/create", &body);
}

json Dispatch(const GhostApi &api, const json &req) {
    const auto action = req.at("action").get<std::string>();
    // Re-read the host and disk on each action: a previously safe directory
    // can become a junction after the UI last refreshed.
    auto state = Inventory(api);
    if (!Ok(state) || action == "list")
        return state;
    if (action == "create")
        return Change(api, req, state, true);
    for (const auto &t : state.at("profiles")) {
        if (t.at("targetId") != req.at("targetId"))
            continue;
        const json body = {{"targetId", t.at("targetId")}};
        if (action == "stop")
            return t.at("running") == true ? api.Call(L"targets/stop", &body) : json{{"status", "ok"}};
        if (t.at("running") == true)
            return Error("target_running");
        if (action == "update")
            return Change(api, req, state, false);
        if (action == "remove")
            return api.Call(L"targets/remove", &body);
        if (action == "launch") {
            if (t.at("isolated") != true)
                return Error(t.at("profileError").get<std::string>());
            for (const auto &other : state.at("profiles"))
                if (other.at("targetId") != t.at("targetId") &&
                    EqualPath(ComparablePath(LocalPath(other.at("dataDir"))),
                              ComparablePath(LocalPath(t.at("dataDir")))))
                    return Error("duplicate_data_dir");
            return api.Call(L"targets/launch", &body);
        }
        return Error("invalid_request");
    }
    return Error("target_not_found");
}

} // namespace

int main() {
    if (!GetEnvironmentVariableW(L"GHOST_PLUGIN_ID", nullptr, 0))
        return 1;
    try {
        std::string line;
        if (!std::getline(std::cin, line) || line.size() > 65536)
            throw std::runtime_error("missing plugin handshake");
        const auto hello = json::parse(line);
        if (hello.at("v") != 1 || hello.at("pluginId") != "com.ghostproxifier.chatgpt-launcher")
            throw std::runtime_error("invalid plugin handshake");
        const auto origin = hello.at("apiBase").get<std::string>();
        const GhostApi api(LocalPort(origin), hello.at("token").get<std::string>());
        const auto stopName = StringToWChar(hello.at("stopEvent").get<std::string>());
        struct StopEvent {
            HANDLE value;
            ~StopEvent() {
                if (value)
                    CloseHandle(value);
            }
        } stop{OpenEventW(SYNCHRONIZE, FALSE, stopName.c_str())};
        if (!stop.value)
            throw std::runtime_error("missing plugin stop event");
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            throw std::runtime_error("Winsock startup failed");
        const fs::path pluginDir(StringToWChar(hello.at("pluginDir").get<std::string>()));
        const LoopbackUi ui(pluginDir / "ui", origin + " 'self'");
        std::thread stopper([event = stop.value] {
            // A pending host approval can block the request thread for 30 seconds.
            if (WaitForSingleObject(event, INFINITE) == WAIT_OBJECT_0)
                ExitProcess(0);
        });
        stopper.detach();
        std::cout << json({{"v", 1}, {"ok", true}, {"uiUrl", ui.Url()}}).dump() << std::endl;

        ui.Serve([&](const json &request) { return Dispatch(api, request); });
        return 1;
    } catch (const std::exception &error) {
        std::cout << json({{"v", 1}, {"ok", false}, {"error", error.what()}})
                         .dump(-1, ' ', false, json::error_handler_t::replace)
                  << std::endl;
        return 1;
    }
}
