#include "app/DesktopPreferences.hpp"
#include "app/DesktopPreferencesFormat.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <shlobj.h>

#include <atomic>
#include <charconv>
#include <fstream>
#include <memory>

namespace procglass {
namespace fs = std::filesystem;
namespace {
#ifdef PROCGLASS_WINDOWS_DIRECT
constexpr auto counterKey = "NvidiaDirectCounters";
#elif defined(PROCGLASS_WINDOWS_NVIDIA)
constexpr auto counterKey = "NvidiaCounters";
#endif
constexpr std::size_t fileLimit = 4 * 1024 * 1024;
std::string_view trim(std::string_view text) {
    const auto begin = text.find_first_not_of(" \t\r");
    if (begin == text.npos)
        return {};
    return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
}
void readBool(std::string_view text, bool& value) {
    if (text == "true" || text == "false")
        value = text == "true";
}
void readCount(std::string_view text, int& value) {
    int number{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
    if (result.ec == std::errc{} && result.ptr == text.data() + text.size() && number >= 0 && number <= 3)
        value = number;
}
constexpr std::string_view escaped = R"(\;snrt)";
constexpr std::string_view literal = "\\; \n\r\t";
std::optional<std::vector<GraphSpec>> readGraphList(std::string_view text, std::size_t limit) {
    std::vector<GraphSpec> result;
    std::string item;
    bool escape{}, clipped{};
    auto add = [&] {
        if (!clipped && result.size() < limit)
            detail::appendGraphSpec(result, item);
        item.clear();
        clipped = false;
    };
    for (char ch : text) {
        if (escape) {
            const auto code = escaped.find(ch);
            if (code == escaped.npos)
                return {};
            ch = literal[code];
            escape = false;
        } else if (ch == '\\') {
            escape = true;
            continue;
        } else if (ch == ';') {
            add();
            continue;
        }
        if (item.size() < detail::deviceIdLimit + 16)
            item.push_back(ch);
        else
            clipped = true;
    }
    if (escape)
        return {};
    add();
    return result;
}
void writeGraphList(std::string& data, std::string_view key, std::span<const GraphSpec> items, std::size_t limit) {
    data += key;
    data += '=';
    for (const auto& spec : items.first(std::min(items.size(), limit))) {
        if (spec.device.size() > detail::deviceIdLimit || spec.device.find('\0') != std::string::npos)
            continue;
        data += resourceLabel(spec.resource);
        if (!spec.device.empty()) {
            data += '=';
            for (char ch : spec.device) {
                const auto code = literal.find(ch);
                if (code != literal.npos) {
                    data += '\\';
                    data += escaped[code];
                } else
                    data += ch;
            }
        }
        data += ';';
    }
    data += '\n';
}
} // namespace

fs::path preferencesPath() {
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        return {};
    PWSTR native{};
    const auto status = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &native);
    if (SUCCEEDED(apartment))
        CoUninitialize();
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> base(native, CoTaskMemFree);
    return SUCCEEDED(status) && base ? fs::path(base.get()) / L"ProcGlass" / L"settings.ini" : fs::path{};
}

DesktopPreferences loadPreferences(const fs::path& path) {
    DesktopPreferences preferences;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto length = input.tellg();
    if (length <= 0 || length > static_cast<std::streamoff>(fileLimit))
        return preferences;
    std::string data(static_cast<std::size_t>(length), '\0');
    input.seekg(0);
    if (!input.read(data.data(), static_cast<std::streamsize>(data.size())) || data.find('\0') != data.npos)
        return preferences;
    std::string_view remaining{data};
    if (remaining.starts_with("\xEF\xBB\xBF"))
        remaining.remove_prefix(3);
    std::string_view section;
    while (!remaining.empty()) {
        const auto newline = remaining.find('\n');
        const auto line = trim(remaining.substr(0, newline));
        remaining.remove_prefix(newline == remaining.npos ? remaining.size() : newline + 1);
        if (line.empty() || line[0] == '#' || line[0] == ';')
            continue;
        if (line.starts_with('[') && line.ends_with(']')) {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        const auto sep = line.find('=');
        if (sep == line.npos)
            continue;
        const auto key = trim(line.substr(0, sep));
        const auto value = trim(line.substr(sep + 1));
        if (section == "Desktop") {
            if (key == "MinimizeToTrayOnClose")
                readBool(value, preferences.minimizeToTrayOnClose);
            else if (key == "StartMinimizedInTray")
                readBool(value, preferences.startMinimizedInTray);
#ifdef PROCGLASS_WINDOWS_NVIDIA
            else if (key == counterKey)
                readBool(value, preferences.nvidiaCounters);
#endif
#ifdef PROCGLASS_WINDOWS_GENERATED
            else if (key == "NvidiaProfilePrompted")
                readBool(value, preferences.nvidiaProfilePrompted);
#endif
#ifdef PROCGLASS_WINDOWS_SAMPLER
            else if (key == "AskNvidiaElevationAtStartup")
                readBool(value, preferences.askNvidiaElevationAtStartup);
#endif
            else if (key == "FastWorkloads")
                readBool(value, preferences.fastWindowsWorkloads);
        } else if (section == "Graphs") {
            if (key == "PeakLabels")
                readCount(value, preferences.peakLabels);
            else if (key == "TemperaturePeakLabels")
                readCount(value, preferences.temperaturePeakLabels);
            else if (key == "HoverContributors")
                readCount(value, preferences.hoverContributors);
            else if (key == "Rows")
                preferences.graphs.rows = readGraphList(value, GraphLayout::limit);
            else if (key == "TrayHidden")
                preferences.hiddenTrayGraphs =
                    readGraphList(value, DesktopPreferences::trayPreferenceLimit).value_or(std::vector<GraphSpec>{});
        }
    }
#ifdef PROCGLASS_WINDOWS_GENERATED
    // A previous direct-driver opt-in predates automatic disk caching.
    if (!preferences.nvidiaProfilePrompted)
        preferences.nvidiaCounters = false;
#endif
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (!preferences.nvidiaCounters)
        preferences.askNvidiaElevationAtStartup = false;
#endif
    return preferences;
}

bool savePreferences(const fs::path& path, const DesktopPreferences& preferences) {
    if (path.empty())
        return false;
    std::error_code error;
    if (!path.parent_path().empty()) {
        fs::create_directories(path.parent_path(), error);
        if (error)
            return false;
    }
    std::string data = "[Desktop]\nMinimizeToTrayOnClose=";
    data += preferences.minimizeToTrayOnClose ? "true" : "false";
    data += "\nStartMinimizedInTray=";
    data += preferences.startMinimizedInTray ? "true" : "false";
#ifdef PROCGLASS_WINDOWS_NVIDIA
    data += '\n';
    data += counterKey;
    data += '=';
    data += preferences.nvidiaCounters ? "true" : "false";
#endif
#ifdef PROCGLASS_WINDOWS_GENERATED
    if (preferences.nvidiaProfilePrompted)
        data += "\nNvidiaProfilePrompted=true";
#endif
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (preferences.nvidiaCounters && preferences.askNvidiaElevationAtStartup)
        data += "\nAskNvidiaElevationAtStartup=true";
#endif
    data += "\nFastWorkloads=";
    data += preferences.fastWindowsWorkloads ? "true" : "false";
    data += "\n\n[Graphs]\nPeakLabels=" + std::to_string(preferences.peakLabels) +
            "\nTemperaturePeakLabels=" + std::to_string(preferences.temperaturePeakLabels) +
            "\nHoverContributors=" + std::to_string(preferences.hoverContributors) + '\n';
    if (preferences.graphs.rows)
        writeGraphList(data, "Rows", *preferences.graphs.rows, GraphLayout::limit);
    writeGraphList(data, "TrayHidden", preferences.hiddenTrayGraphs, DesktopPreferences::trayPreferenceLimit);
    static std::atomic_uint sequence{};
    auto temporary = path;
    temporary += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) + L"." +
                 std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
    auto file = windows::detail::ownHandle(
        CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return false;
    DWORD written{};
    const bool ready = WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                       written == data.size() && FlushFileBuffers(file.get());
    file.reset();
    if (ready && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary.c_str());
    return false;
}
} // namespace procglass
