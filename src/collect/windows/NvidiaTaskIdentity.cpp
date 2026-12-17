#include "collect/windows/NvidiaTask.hpp"
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

#include <array>
#include <memory>

namespace procglass::windows::detail::task {
namespace {
std::wstring user(HANDLE process) {
    HANDLE raw{};
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw))
        return {};
    const auto token = ownHandle(raw);
    alignas(TOKEN_USER) std::array<unsigned char, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> storage{};
    DWORD size{};
    LPWSTR text{};
    if (!GetTokenInformation(token.get(), TokenUser, storage.data(), static_cast<DWORD>(storage.size()), &size) ||
        !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(storage.data())->User.Sid, &text))
        return {};
    const std::unique_ptr<void, decltype(&LocalFree)> owner(text, LocalFree);
    return text;
}

bool trustedPrincipal(PSID sid) {
    if (!sid || !IsValidSid(sid))
        return false;
    if (IsWellKnownSid(sid, WinBuiltinAdministratorsSid) || IsWellKnownSid(sid, WinLocalSystemSid))
        return true;
    // Windows Modules Installer can own the Program Files directory.
    PSID service{};
    if (!ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &service))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> owner(service, LocalFree);
    return EqualSid(service, sid);
}

bool trustedPath(const std::wstring& path, bool directory) {
    const auto file = ownHandle(CreateFileW(
        path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!file || !GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &info, sizeof(info)) ||
        (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory)
        return false;
    PSID owner{};
    PACL acl{};
    PSECURITY_DESCRIPTOR descriptor{};
    if (GetSecurityInfo(file.get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
                        nullptr, &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> security(descriptor, LocalFree);
    return protectedAcl(owner, acl);
}
} // namespace

bool protectedAcl(PSID owner, PACL acl) {
    if (!trustedPrincipal(owner) || !acl || !IsValidAcl(acl))
        return false;
    constexpr DWORD modify = GENERIC_WRITE | GENERIC_ALL | DELETE | WRITE_DAC | WRITE_OWNER | FILE_WRITE_DATA |
                             FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA | FILE_DELETE_CHILD;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void* entry{};
        if (!GetAce(acl, i, &entry))
            return false;
        const auto ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        if ((ace->Header.AceFlags & INHERIT_ONLY_ACE) || ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            ((ace->Mask & modify) && !trustedPrincipal(&ace->SidStart)))
            return false;
    }
    return true;
}

Identity identity() {
    PWSTR path{};
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
        FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX64, KF_FLAG_DEFAULT, nullptr, &path)))
        return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> base(path, CoTaskMemFree);
    Identity id;
    id.sid = user(GetCurrentProcess());
    if (id.sid.empty())
        return {};
    id.folder = std::wstring(path) + L"\\ProcGlass";
    id.desktop = id.folder + L"\\procglass.exe";
    id.sampler = id.folder + L"\\procglass-nvidia-sampler.exe";
    id.pipe = L"\\\\.\\pipe\\ProcGlass.Nvidia.Task." + id.sid + L"." + std::to_wstring(session);
    return id;
}

bool trustedFiles(const Identity& id) {
    return !id.sid.empty() && trustedPath(id.folder.substr(0, id.folder.rfind(L'\\')), true) &&
           trustedPath(id.folder, true) && trustedPath(id.desktop, false) && trustedPath(id.sampler, false);
}

bool peer(HANDLE process, const Identity& id, bool sampler) {
    const auto& expected = sampler ? id.sampler : id.desktop;
    std::wstring name(32768, L'\0');
    DWORD size = static_cast<DWORD>(name.size()), session{}, ours{};
    if (expected.empty() || !QueryFullProcessImageNameW(process, 0, name.data(), &size) ||
        !ProcessIdToSessionId(GetProcessId(process), &session) || !ProcessIdToSessionId(GetCurrentProcessId(), &ours) ||
        session != ours)
        return false;
    name.resize(size);
    return _wcsicmp(name.c_str(), expected.c_str()) == 0 && user(process) == id.sid;
}
} // namespace procglass::windows::detail::task
