#include "collect/windows/NvidiaTask.hpp"
#include "collect/windows/NvidiaSampler.hpp"

#include <array>
#include <objbase.h>
#include <sddl.h>
#include <string_view>
#include <taskschd.h>
#include <wrl/client.h>

namespace procglass::windows::detail::task {
namespace {
using Microsoft::WRL::ComPtr;
constexpr auto description = L"ProcGlass on-demand NVIDIA counter sampler (v1)";
struct Text {
    BSTR value{};
    Text() = default;
    explicit Text(const wchar_t* s) : value(SysAllocString(s)) {}
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;
    ~Text() {
        SysFreeString(value);
    }
    VARIANT variant() const {
        VARIANT v{};
        v.vt = VT_BSTR;
        v.bstrVal = value;
        return v;
    }
    std::wstring_view view() const {
        return value ? std::wstring_view(value, SysStringLen(value)) : std::wstring_view{};
    }
};

bool administratorAccount() {
    HANDLE raw{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
        return false;
    const auto token = ownHandle(raw);
    TOKEN_ELEVATION_TYPE type{};
    DWORD size{};
    return GetTokenInformation(token.get(), TokenElevationType, &type, sizeof(type), &size) &&
           (type == TokenElevationTypeLimited || sampler::isElevated());
}

bool accountMatches(const Text& principal, const std::wstring& sid) {
    if (principal.view() == sid)
        return true;
    if (!principal.value)
        return false;
    std::array<unsigned char, SECURITY_MAX_SID_SIZE> account{};
    wchar_t domain[256]{};
    DWORD bytes = sizeof(account), length = 256;
    SID_NAME_USE use{};
    PSID expected{};
    if (!LookupAccountNameW(nullptr, principal.value, account.data(), &bytes, domain, &length, &use) ||
        !ConvertStringSidToSidW(sid.c_str(), &expected))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> owner(expected, LocalFree);
    return EqualSid(expected, account.data());
}

bool secure(IRegisteredTask* item) {
    Text sddl;
    PSECURITY_DESCRIPTOR descriptor{};
    if (FAILED(item->GetSecurityDescriptor(OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &sddl.value)) ||
        !sddl.value ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.value, SDDL_REVISION_1, &descriptor, nullptr))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> storage(descriptor, LocalFree);
    PSID owner{};
    PACL acl{};
    BOOL present{}, defaulted{};
    return GetSecurityDescriptorOwner(descriptor, &owner, &defaulted) &&
           GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted) && present && protectedAcl(owner, acl);
}

// Only ever run or remove our own fixed, argument-free action. An unrelated
// registration with the same name is a conflict, never an update target.
bool matches(IRegisteredTask* item, const Identity& id, const std::wstring& sid) {
    ComPtr<ITaskDefinition> definition;
    ComPtr<IRegistrationInfo> info;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    ComPtr<ITriggerCollection> triggers;
    ComPtr<IPrincipal> principal;
    Text label, path, arguments, folder, user;
    TASK_LOGON_TYPE logon{};
    TASK_RUNLEVEL_TYPE level{};
    LONG count{};
    return SUCCEEDED(item->get_Definition(&definition)) && SUCCEEDED(definition->get_RegistrationInfo(&info)) &&
           SUCCEEDED(info->get_Description(&label.value)) && label.view() == description &&
           SUCCEEDED(definition->get_Actions(&actions)) && SUCCEEDED(actions->get_Count(&count)) && count == 1 &&
           SUCCEEDED(actions->get_Item(1, &action)) && SUCCEEDED(action.As(&exec)) &&
           SUCCEEDED(exec->get_Path(&path.value)) && path.view() == id.sampler &&
           SUCCEEDED(exec->get_Arguments(&arguments.value)) && arguments.view().empty() &&
           SUCCEEDED(exec->get_WorkingDirectory(&folder.value)) && folder.view() == id.folder &&
           SUCCEEDED(definition->get_Triggers(&triggers)) && SUCCEEDED(triggers->get_Count(&count)) && count == 0 &&
           SUCCEEDED(definition->get_Principal(&principal)) && SUCCEEDED(principal->get_UserId(&user.value)) &&
           accountMatches(user, sid) && SUCCEEDED(principal->get_LogonType(&logon)) &&
           logon == TASK_LOGON_INTERACTIVE_TOKEN && SUCCEEDED(principal->get_RunLevel(&level)) &&
           level == TASK_RUNLEVEL_HIGHEST;
}

struct Scheduler {
    HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    ComPtr<IRegisteredTask> item;
    Scheduler() = default;
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;
    ~Scheduler() {
        item.Reset();
        root.Reset();
        service.Reset();
        if (SUCCEEDED(apartment))
            CoUninitialize();
    }
    bool open() {
        Text path(L"\\");
        return (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) && path.value &&
               SUCCEEDED(
                   CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))) &&
               SUCCEEDED(service->Connect({}, {}, {}, {})) && SUCCEEDED(service->GetFolder(path.value, &root));
    }

    NvidiaTask find(const Identity& id) {
        Text name((namePrefix + id.sid).c_str());
        if (!name.value || !open())
            return NvidiaTask::invalid;
        const auto hr = root->GetTask(name.value, &item);
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
            return NvidiaTask::missing;
        VARIANT_BOOL enabled{};
        if (FAILED(hr) || !matches(item.Get(), id, id.sid) || !secure(item.Get()) ||
            FAILED(item->get_Enabled(&enabled)) || !enabled)
            return NvidiaTask::invalid;
        return NvidiaTask::ready;
    }

    bool install(const Identity& id) {
        Text name((namePrefix + id.sid).c_str()), sid(id.sid.c_str()), label(description), path(id.sampler.c_str()),
            directory(id.folder.c_str()), unlimited(L"PT0S");
        Text permissions((L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;" + id.sid + L")").c_str());
        ComPtr<ITaskDefinition> definition;
        ComPtr<IRegistrationInfo> info;
        ComPtr<IPrincipal> principal;
        ComPtr<ITaskSettings> settings;
        ComPtr<IActionCollection> actions;
        ComPtr<IAction> action;
        ComPtr<IExecAction> exec;
        if (!name.value || !sid.value || !label.value || !path.value || !directory.value || !permissions.value ||
            !unlimited.value || FAILED(service->NewTask(0, &definition)) ||
            FAILED(definition->get_RegistrationInfo(&info)) || FAILED(info->put_Description(label.value)) ||
            FAILED(definition->get_Principal(&principal)) || FAILED(principal->put_UserId(sid.value)) ||
            FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) ||
            FAILED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)) || FAILED(definition->get_Settings(&settings)) ||
            FAILED(settings->put_AllowDemandStart(VARIANT_TRUE)) ||
            FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW)) ||
            FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) ||
            FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) ||
            FAILED(settings->put_ExecutionTimeLimit(unlimited.value)) || FAILED(definition->get_Actions(&actions)) ||
            FAILED(actions->Create(TASK_ACTION_EXEC, &action)) || FAILED(action.As(&exec)) ||
            FAILED(exec->put_Path(path.value)) || FAILED(exec->put_WorkingDirectory(directory.value)))
            return false;
        if (FAILED(root->RegisterTaskDefinition(name.value, definition.Get(), TASK_CREATE | TASK_DONT_ADD_PRINCIPAL_ACE,
                                                sid.variant(), {}, TASK_LOGON_INTERACTIVE_TOKEN, permissions.variant(),
                                                &item)))
            return false;
        if (matches(item.Get(), id, id.sid) && secure(item.Get()))
            return true;
        root->DeleteTask(name.value, 0);
        return false;
    }
};
} // namespace

NvidiaTask inspect() {
    const auto id = identity();
    if (!peer(GetCurrentProcess(), id, false) || !trustedFiles(id) || !administratorAccount())
        return NvidiaTask::unavailable;
    Scheduler scheduler;
    return scheduler.find(id);
}

bool run() {
    const auto id = identity();
    Scheduler scheduler;
    if (!peer(GetCurrentProcess(), id, false) || !trustedFiles(id) || scheduler.find(id) != NvidiaTask::ready)
        return false;
    ComPtr<IRunningTask> running;
    return SUCCEEDED(scheduler.item->Run({}, &running)) && running;
}

int apply(NvidiaTaskAction action, std::string_view expectedSid) {
    const auto id = identity();
    if (!sampler::isElevated() || !peer(GetCurrentProcess(), id, false) || !trustedFiles(id) ||
        std::wstring(expectedSid.begin(), expectedSid.end()) != id.sid)
        return 2;
    Scheduler scheduler;
    const auto state = scheduler.find(id);
    if (action == NvidiaTaskAction::install)
        return state == NvidiaTask::ready || (state == NvidiaTask::missing && scheduler.install(id)) ? 0 : 1;
    if (action != NvidiaTaskAction::remove)
        return 2;
    if (state == NvidiaTask::missing)
        return 0;
    Text name((namePrefix + id.sid).c_str());
    return name.value && scheduler.item && matches(scheduler.item.Get(), id, id.sid) && secure(scheduler.item.Get()) &&
                   SUCCEEDED(scheduler.root->DeleteTask(name.value, 0))
               ? 0
               : 1;
}

NvidiaTaskResult configure(NvidiaTaskAction action) {
    const auto id = identity();
    if (!peer(GetCurrentProcess(), id, false) || !trustedFiles(id) || !administratorAccount() ||
        action == NvidiaTaskAction::none)
        return NvidiaTaskResult::failed;
    if (sampler::isElevated())
        return task::apply(action, std::string(id.sid.begin(), id.sid.end())) == 0 ? NvidiaTaskResult::none
                                                                                   : NvidiaTaskResult::failed;
    const auto args =
        (action == NvidiaTaskAction::install ? L"--register-nvidia-task " : L"--unregister-nvidia-task ") + id.sid;
    const auto child = sampler::elevate(id.desktop.c_str(), args.c_str());
    if (!child)
        return child.error() == NvidiaIssue::elevationCancelled ? NvidiaTaskResult::cancelled
                                                                : NvidiaTaskResult::failed;
    DWORD code{};
    return WaitForSingleObject(child->get(), 30000) == WAIT_OBJECT_0 && GetExitCodeProcess(child->get(), &code) && !code
               ? NvidiaTaskResult::none
               : NvidiaTaskResult::failed;
}

// A machine uninstall runs before Windows Installer removes the binaries.
// Upgrades leave each user's opt-in intact.
int uninstall() {
    const auto id = identity();
    Scheduler scheduler;
    if (id.sid != L"S-1-5-18" || !peer(GetCurrentProcess(), id, false) || !trustedFiles(id) || !scheduler.open())
        return 1;
    ComPtr<IRegisteredTaskCollection> tasks;
    LONG count{};
    if (FAILED(scheduler.root->GetTasks(TASK_ENUM_HIDDEN, &tasks)) || FAILED(tasks->get_Count(&count)))
        return 1;
    bool ok = true;
    for (LONG i = count; i > 0; --i) {
        VARIANT index{};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IRegisteredTask> item;
        Text name;
        if (FAILED(tasks->get_Item(index, &item)) || FAILED(item->get_Name(&name.value)) ||
            !name.view().starts_with(namePrefix))
            continue;
        const std::wstring sid(name.view().substr(std::size(namePrefix) - 1));
        if (sid.starts_with(L"S-1-") && matches(item.Get(), id, sid) && secure(item.Get()))
            ok &= SUCCEEDED(scheduler.root->DeleteTask(name.value, 0));
    }
    return ok ? 0 : 1;
}
} // namespace procglass::windows::detail::task
