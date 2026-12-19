/* D3D12's "device removed extended data" (on; FREEFALL_DRED=0 turns it off). The driver keeps a trail of
 * the commands the GPU finished ("breadcrumbs", with the labels the GPU drawing puts between its
 * passes); when the GPU hangs or the game crashes, the trail is written to tnfree.log, ending at the
 * command the GPU was on. Turned on before the renderer makes its device; the device itself is
 * found again afterwards (D3D12 keeps one device per graphics card: asking for one returns it). */
#ifdef _WIN32
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <SDL3/SDL.h>
#include "port.h"
#include "gpuland.h"

int port_dred_on;
static ID3D12Device *dred_dev;
static int dumped;

typedef HRESULT(WINAPI *dbg_fn)(REFIID, void **);
typedef HRESULT(WINAPI *dev_fn)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
typedef HRESULT(WINAPI *fac_fn)(REFIID, void **);

/* before the renderer is made */
void port_dred_enable(void)
{
    static int tried;
    HMODULE d;
    dbg_fn get;
    ID3D12DeviceRemovedExtendedDataSettings1 *s1 = NULL;
    ID3D12DeviceRemovedExtendedDataSettings *s = NULL;

    /* on unless FREEFALL_DRED=0: a hang has to leave its trail whichever way the game was started */
    if (tried++ || (SDL_getenv("FREEFALL_DRED") && !SDL_atoi(SDL_getenv("FREEFALL_DRED"))))
        return;
    d = LoadLibraryA("d3d12.dll");
    get = d ? (dbg_fn)(void *)GetProcAddress(d, "D3D12GetDebugInterface") : NULL;
    if (!get) {
        port_log("DRED: D3D12 not found\n");
        return;
    }
    if (SUCCEEDED(get(&IID_ID3D12DeviceRemovedExtendedDataSettings1, (void **)&s1))) {
        ID3D12DeviceRemovedExtendedDataSettings1_SetAutoBreadcrumbsEnablement(s1, D3D12_DRED_ENABLEMENT_FORCED_ON);
        ID3D12DeviceRemovedExtendedDataSettings1_SetPageFaultEnablement(s1, D3D12_DRED_ENABLEMENT_FORCED_ON);
        ID3D12DeviceRemovedExtendedDataSettings1_SetBreadcrumbContextEnablement(s1, D3D12_DRED_ENABLEMENT_FORCED_ON);
        ID3D12DeviceRemovedExtendedDataSettings1_Release(s1);
        port_dred_on = 2;
    } else if (SUCCEEDED(get(&IID_ID3D12DeviceRemovedExtendedDataSettings, (void **)&s))) {
        ID3D12DeviceRemovedExtendedDataSettings_SetAutoBreadcrumbsEnablement(s, D3D12_DRED_ENABLEMENT_FORCED_ON);
        ID3D12DeviceRemovedExtendedDataSettings_SetPageFaultEnablement(s, D3D12_DRED_ENABLEMENT_FORCED_ON);
        ID3D12DeviceRemovedExtendedDataSettings_Release(s);
        port_dred_on = 1;
    }
    port_log("DRED: %s\n", port_dred_on == 2 ? "breadcrumbs, their labels and page faults on"
                           : port_dred_on ? "breadcrumbs and page faults on (no labels)" : "not available");
}

/* after the renderer is made: the device it made (the same graphics card SDL picks) */
void port_dred_attach(void)
{
    HMODULE d, x;
    dev_fn mk;
    fac_fn fac;
    IDXGIFactory6 *f6 = NULL;
    IDXGIAdapter1 *ad = NULL;

    if (!port_dred_on || dred_dev)
        return;
    d = GetModuleHandleA("d3d12.dll");
    x = LoadLibraryA("dxgi.dll");
    mk = d ? (dev_fn)(void *)GetProcAddress(d, "D3D12CreateDevice") : NULL;
    fac = x ? (fac_fn)(void *)GetProcAddress(x, "CreateDXGIFactory1") : NULL;
    if (!mk || !fac || FAILED(fac(&IID_IDXGIFactory6, (void **)&f6)))
        return;
    if (SUCCEEDED(IDXGIFactory6_EnumAdapterByGpuPreference(f6, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                          &IID_IDXGIAdapter1, (void **)&ad))) {
        if (FAILED(mk((IUnknown *)ad, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dred_dev)))
            dred_dev = NULL;
        IDXGIAdapter1_Release(ad);
    }
    IDXGIFactory6_Release(f6);
    port_log("DRED: %s\n", dred_dev ? "the renderer's device found" : "the renderer's device not found");
}

static const char *op_name(D3D12_AUTO_BREADCRUMB_OP op)
{
    static const char *n[] = {
        "SetMarker", "BeginEvent", "EndEvent", "DrawInstanced", "DrawIndexedInstanced",
        "ExecuteIndirect", "Dispatch", "CopyBufferRegion", "CopyTextureRegion", "CopyResource",
        "CopyTiles", "ResolveSubresource", "ClearRenderTargetView", "ClearUnorderedAccessView",
        "ClearDepthStencilView", "ResourceBarrier", "ExecuteBundle", "Present", "ResolveQueryData",
        "BeginSubmission", "EndSubmission", "DecodeFrame", "ProcessFrames", "AtomicCopyBufferUint",
        "AtomicCopyBufferUint64", "ResolveSubresourceRegion", "WriteBufferImmediate", "DecodeFrame1",
        "SetProtectedResourceSession", "DecodeFrame2", "ProcessFrames1", "BuildRaytracingAccelerationStructure",
        "EmitRaytracingAccelerationStructurePostbuildInfo", "CopyRaytracingAccelerationStructure",
        "DispatchRays", "InitializeMetaCommand", "ExecuteMetaCommand", "EstimateMotion",
        "ResolveMotionVectorHeap", "SetPipelineState1", "InitializeExtensionCommand",
        "ExecuteExtensionCommand", "DispatchMesh", "EncodeFrame", "ResolveEncoderOutputMetadata",
        "Barrier", "BeginCommandList", "DispatchGraph", "SetProgram", "ProcessFrames2",
    };
    static char num[16];
    if ((unsigned)op < sizeof n / sizeof n[0])
        return n[op];
    SDL_snprintf(num, sizeof num, "op %d", (int)op);
    return num;
}

/* a node's label at breadcrumb i (the latest label at or before it) */
static const WCHAR *label_at(const D3D12_AUTO_BREADCRUMB_NODE1 *b, UINT i)
{
    const WCHAR *s = NULL;
    UINT k, best = 0;
    for (k = 0; k < b->BreadcrumbContextsCount; k++)
        if (b->pBreadcrumbContexts[k].BreadcrumbIndex <= i && b->pBreadcrumbContexts[k].BreadcrumbIndex >= best) {
            best = b->pBreadcrumbContexts[k].BreadcrumbIndex;
            s = b->pBreadcrumbContexts[k].pContextString;
        }
    return s;
}

/* the trail in tnfree.log, once: the command lists the GPU had not finished, around where it stopped */
void port_dred_dump(const char *why)
{
    ID3D12DeviceRemovedExtendedData1 *x1 = NULL;
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 bo;
    D3D12_DRED_PAGE_FAULT_OUTPUT1 pf;
    const D3D12_AUTO_BREADCRUMB_NODE1 *b;
    HRESULT why_hr;
    int nodes = 0, shown = 0;

    if (!dred_dev || dumped)
        return;
    dumped = 1;
    why_hr = ID3D12Device_GetDeviceRemovedReason(dred_dev);
    port_log("DRED (%s): the device's removed reason %08lX\n", why, (unsigned long)why_hr);
    if (port_dred_on < 2 || FAILED(ID3D12Device_QueryInterface(dred_dev, &IID_ID3D12DeviceRemovedExtendedData1, (void **)&x1))) {
        port_log("DRED: no breadcrumbs to read\n");
        return;
    }
    memset(&bo, 0, sizeof bo);
    if (SUCCEEDED(ID3D12DeviceRemovedExtendedData1_GetAutoBreadcrumbsOutput1(x1, &bo))) {
        for (b = bo.pHeadAutoBreadcrumbNode; b; b = b->pNext) {
            UINT done = b->pLastBreadcrumbValue ? *b->pLastBreadcrumbValue : 0, i, lo, hi;
            const WCHAR *last = NULL;
            UINT c;
            nodes++;
            /* one line for every list in the trail (the finished ones too: the one before the
             * stop may be what the card was still working on), with the labels it holds */
            port_log("DRED: #%d %ls: %u of %u%s", nodes, b->pCommandListDebugNameW ? b->pCommandListDebugNameW : L"-",
                     done, b->BreadcrumbCount, done < b->BreadcrumbCount ? " NOT FINISHED" : "");
            for (c = 0; c < b->BreadcrumbContextsCount && c < 14; c++)
                port_log(" [%ls @%u]", b->pBreadcrumbContexts[c].pContextString, b->pBreadcrumbContexts[c].BreadcrumbIndex);
            port_log("\n");
            if (done >= b->BreadcrumbCount || shown >= 6)
                continue;
            shown++;
            port_log("DRED: command list %ls (queue %ls): %u of %u commands done\n",
                     b->pCommandListDebugNameW ? b->pCommandListDebugNameW : L"-",
                     b->pCommandQueueDebugNameW ? b->pCommandQueueDebugNameW : L"-", done, b->BreadcrumbCount);
            lo = done > 40 ? done - 40 : 0;
            hi = done + 12 < b->BreadcrumbCount ? done + 12 : b->BreadcrumbCount;
            for (i = lo; i < hi; i++) {
                const WCHAR *l = label_at(b, i);
                if (l && l != last)
                    port_log("DRED:   [%ls]\n", l);
                last = l;
                port_log("DRED:   %4u %s%s\n", i, op_name(b->pCommandHistory[i]),
                         i == done ? "   <- the GPU stopped here (the first not finished)" : "");
            }
        }
        port_log("DRED: %d command lists in the trail, %d not finished\n", nodes, shown);
    }
    memset(&pf, 0, sizeof pf);
    if (SUCCEEDED(ID3D12DeviceRemovedExtendedData1_GetPageFaultAllocationOutput1(x1, &pf)) && pf.PageFaultVA) {
        const D3D12_DRED_ALLOCATION_NODE1 *a;
        port_log("DRED: page fault at GPU address %016llX\n", (unsigned long long)pf.PageFaultVA);
        for (a = pf.pHeadExistingAllocationNode; a; a = a->pNext)
            port_log("DRED:   existing allocation %ls (type %d)\n", a->ObjectNameW ? a->ObjectNameW : L"-", (int)a->AllocationType);
        for (a = pf.pHeadRecentFreedAllocationNode; a; a = a->pNext)
            port_log("DRED:   recently freed allocation %ls (type %d)\n", a->ObjectNameW ? a->ObjectNameW : L"-", (int)a->AllocationType);
    } else
        port_log("DRED: no page fault\n");
    ID3D12DeviceRemovedExtendedData1_Release(x1);
}

/* now and then from the GPU drawing: the trail as soon as the device is gone */
void port_dred_check(void)
{
    static unsigned n;
    static int removed;
    if (!dred_dev || dumped || (n++ & 15))
        return;
    if (!removed && SDL_getenv("FREEFALL_DRED_REMOVE") &&
        SDL_GetTicks() >= (Uint64)SDL_atoi(SDL_getenv("FREEFALL_DRED_REMOVE"))) {
        /* (testing the trail: the device removed on purpose) */
        ID3D12Device5 *d5 = NULL;
        removed = 1;
        if (SUCCEEDED(ID3D12Device_QueryInterface(dred_dev, &IID_ID3D12Device5, (void **)&d5))) {
            port_log("DRED: removing the device (FREEFALL_DRED_REMOVE)\n");
            ID3D12Device5_RemoveDevice(d5);
            ID3D12Device5_Release(d5);
        }
    }
    if (FAILED(ID3D12Device_GetDeviceRemovedReason(dred_dev)))
        port_dred_dump("the device was lost");
}
#else
int port_dred_on;
void port_dred_enable(void) {}
void port_dred_attach(void) {}
void port_dred_dump(const char *why) { (void)why; }
void port_dred_check(void) {}
#endif
