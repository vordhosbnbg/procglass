#pragma once
#include <cstddef>
#include <windows.h>
#include <winternl.h>

#if __has_include(<d3dkmthk.h>)
#include <d3dkmthk.h>
#else
// LLVM-MinGW exports the functions in gdi32 but lacks the WDDM header.
// Keep the x64 ABI local. Unused portions of requests are always zero.
// The assertions below are compiled against both this and the Windows SDK.
namespace procglass::windows::detail::direct {
using D3DKMT_HANDLE = UINT;
constexpr UINT KMTQAITYPE_ADAPTERADDRESS = 6, KMTQAITYPE_PHYSICALADAPTERCOUNT = 30, D3DKMT_ESCAPE_DRIVERPRIVATE = 0;
struct D3DKMT_ADAPTERADDRESS {
    UINT BusNumber, DeviceNumber, FunctionNumber;
};
struct D3DKMT_OPENADAPTERFROMLUID {
    LUID AdapterLuid;
    UINT hAdapter;
};
struct D3DKMT_QUERYADAPTERINFO {
    UINT hAdapter, Type;
    void* pPrivateDriverData;
    UINT PrivateDriverDataSize;
};
struct D3DKMT_CLOSEADAPTER {
    UINT hAdapter;
};
struct alignas(8) D3DKMT_CREATEDEVICE {
    UINT hAdapter, unused, flags, hDevice;
    BYTE buffers[48];
};
struct D3DKMT_DESTROYDEVICE {
    UINT hDevice;
};
struct D3DKMT_ESCAPE {
    UINT hAdapter, hDevice, Type, flags;
    void* pPrivateDriverData;
    UINT PrivateDriverDataSize, context;
};
struct D3DKMT_CREATEPAGINGQUEUE {
    UINT hDevice, priority, hPagingQueue, syncObject;
    void* FenceValueCPUVirtualAddress;
    UINT physicalAdapter;
};
struct D3DDDI_DESTROYPAGINGQUEUE {
    UINT hPagingQueue;
};
struct D3DDDI_ALLOCATIONINFO2 {
    UINT hAllocation;
    BYTE unused[12];
    void* pPrivateDriverData;
    UINT PrivateDriverDataSize;
    BYTE other[68];
};
struct D3DKMT_CREATEALLOCATION {
    UINT hDevice, hResource;
    BYTE unused[36];
    UINT NumAllocations;
    D3DDDI_ALLOCATIONINFO2* pAllocationInfo2;
    struct {
        UINT CreateResource : 1, CreateShared : 1, unused : 4, NtSecuritySharing : 1;
    } Flags;
    UINT64 runtimeResource;
};
struct D3DKMT_DESTROYALLOCATION {
    UINT hDevice, hResource;
    const UINT* allocations;
    UINT count;
};
struct D3DDDI_MAKERESIDENT {
    UINT hPagingQueue, NumAllocations;
    const UINT* AllocationList;
    const UINT* priorities;
    UINT flags;
    UINT64 PagingFenceValue, bytesToTrim;
};
struct D3DKMT_LOCK2 {
    UINT hDevice, hAllocation, flags;
    void* pData;
};
struct D3DKMT_UNLOCK2 {
    UINT hDevice, hAllocation;
};
} // namespace procglass::windows::detail::direct
#endif

namespace procglass::windows::detail::direct {
static_assert(sizeof(void*) == 8 && sizeof(D3DKMT_HANDLE) == 4 && sizeof(D3DKMT_ADAPTERADDRESS) == 12);
static_assert(KMTQAITYPE_ADAPTERADDRESS == 6 && KMTQAITYPE_PHYSICALADAPTERCOUNT == 30 &&
              D3DKMT_ESCAPE_DRIVERPRIVATE == 0);
static_assert(sizeof(D3DKMT_OPENADAPTERFROMLUID) == 12 && sizeof(D3DKMT_QUERYADAPTERINFO) == 24);
static_assert(sizeof(D3DKMT_CREATEDEVICE) == 64 && offsetof(D3DKMT_CREATEDEVICE, hDevice) == 12);
static_assert(sizeof(D3DKMT_ESCAPE) == 32 && offsetof(D3DKMT_ESCAPE, pPrivateDriverData) == 16);
static_assert(sizeof(D3DKMT_CREATEPAGINGQUEUE) == 32 && offsetof(D3DKMT_CREATEPAGINGQUEUE, hPagingQueue) == 8 &&
              offsetof(D3DKMT_CREATEPAGINGQUEUE, FenceValueCPUVirtualAddress) == 16);
static_assert(sizeof(D3DDDI_ALLOCATIONINFO2) == 96 && offsetof(D3DDDI_ALLOCATIONINFO2, pPrivateDriverData) == 16 &&
              offsetof(D3DDDI_ALLOCATIONINFO2, PrivateDriverDataSize) == 24);
static_assert(sizeof(D3DKMT_CREATEALLOCATION) == 72 && offsetof(D3DKMT_CREATEALLOCATION, NumAllocations) == 44 &&
              offsetof(D3DKMT_CREATEALLOCATION, pAllocationInfo2) == 48 &&
              offsetof(D3DKMT_CREATEALLOCATION, Flags) == 56);
static_assert(sizeof(D3DDDI_MAKERESIDENT) == 48 && offsetof(D3DDDI_MAKERESIDENT, PagingFenceValue) == 32);
static_assert(sizeof(D3DKMT_LOCK2) == 24 && offsetof(D3DKMT_LOCK2, pData) == 16 && sizeof(D3DKMT_UNLOCK2) == 8);
static_assert(sizeof(D3DKMT_DESTROYALLOCATION) == 24 && sizeof(D3DDDI_DESTROYPAGINGQUEUE) == 4);

// Resolve only from System32 gdi32. Some MinGW import libraries also
// offer these functions via DXGI, which does not export them on Windows 11.
// Missing entry points disable this backend before opening a device.
class KmtApi {
    HMODULE module_ = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class T> using Function = LONG(WINAPI*)(T*);
    template <class T> Function<T> load(const char* name) const {
        return module_ ? reinterpret_cast<Function<T>>(GetProcAddress(module_, name)) : nullptr;
    }

  public:
    KmtApi() = default;
    KmtApi(const KmtApi&) = delete;
    KmtApi& operator=(const KmtApi&) = delete;
    ~KmtApi() {
        if (module_)
            FreeLibrary(module_);
    }
    Function<D3DKMT_OPENADAPTERFROMLUID> openAdapterFromLuid =
        load<D3DKMT_OPENADAPTERFROMLUID>("D3DKMTOpenAdapterFromLuid");
    Function<const D3DKMT_CLOSEADAPTER> closeAdapter = load<const D3DKMT_CLOSEADAPTER>("D3DKMTCloseAdapter");
    Function<const D3DKMT_QUERYADAPTERINFO> queryAdapterInfo =
        load<const D3DKMT_QUERYADAPTERINFO>("D3DKMTQueryAdapterInfo");
    Function<D3DKMT_CREATEDEVICE> createDevice = load<D3DKMT_CREATEDEVICE>("D3DKMTCreateDevice");
    Function<const D3DKMT_DESTROYDEVICE> destroyDevice = load<const D3DKMT_DESTROYDEVICE>("D3DKMTDestroyDevice");
    Function<const D3DKMT_ESCAPE> escape = load<const D3DKMT_ESCAPE>("D3DKMTEscape");
    Function<D3DKMT_CREATEPAGINGQUEUE> createPagingQueue = load<D3DKMT_CREATEPAGINGQUEUE>("D3DKMTCreatePagingQueue");
    Function<const D3DDDI_DESTROYPAGINGQUEUE> destroyPagingQueue =
        load<const D3DDDI_DESTROYPAGINGQUEUE>("D3DKMTDestroyPagingQueue");
    Function<D3DKMT_CREATEALLOCATION> createAllocation2 = load<D3DKMT_CREATEALLOCATION>("D3DKMTCreateAllocation2");
    Function<const D3DKMT_DESTROYALLOCATION> destroyAllocation =
        load<const D3DKMT_DESTROYALLOCATION>("D3DKMTDestroyAllocation");
    Function<D3DDDI_MAKERESIDENT> makeResident = load<D3DDDI_MAKERESIDENT>("D3DKMTMakeResident");
    Function<D3DKMT_LOCK2> lock2 = load<D3DKMT_LOCK2>("D3DKMTLock2");
    Function<const D3DKMT_UNLOCK2> unlock2 = load<const D3DKMT_UNLOCK2>("D3DKMTUnlock2");
    explicit operator bool() const {
        return openAdapterFromLuid && closeAdapter && queryAdapterInfo && createDevice && destroyDevice && escape &&
               createPagingQueue && destroyPagingQueue && createAllocation2 && destroyAllocation && makeResident &&
               lock2 && unlock2;
    }
};
} // namespace procglass::windows::detail::direct
