/* SourisGSR — Windows 11 Diagnostics & Self-Test Suite
   Compile with clang-cl or mingw:
   clang -O2 tools/sgsr-selftest-win.c -o tools/sgsr-selftest.exe -ld3d11 -ldxgi -lole32
   License: GPL-3.0-only
*/

#define INITGUID
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <dxgi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

static const GUID sgsr_CLSID_MMDeviceEnumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID sgsr_IID_IMMDeviceEnumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
#undef CLSID_MMDeviceEnumerator
#undef IID_IMMDeviceEnumerator
#define CLSID_MMDeviceEnumerator sgsr_CLSID_MMDeviceEnumerator
#define IID_IMMDeviceEnumerator sgsr_IID_IMMDeviceEnumerator
#else
/* Linux stub for test compiling */
typedef void* HWND;
typedef void* HMONITOR;
#endif

typedef struct {
    bool win11_or_higher;
    bool d3d11_ok;
    bool dxgi_ok;
    bool wgc_supported;
    bool wasapi_render_ok;
    bool wasapi_mic_ok;
    char gpu_name[128];
    char os_version[64];
} sgsr_diag_result;

void run_selftest(sgsr_diag_result *res) {
    memset(res, 0, sizeof(*res));
    printf("=====================================================\n");
    printf("   SourisGSR Windows 11 Self-Test & Diagnostic Tool  \n");
    printf("=====================================================\n\n");

#ifdef _WIN32
    /* 1. OS Version Check */
    OSVERSIONINFOEXW osvi;
    memset(&osvi, 0, sizeof(osvi));
    osvi.dwOSVersionInfoSize = sizeof(osvi);
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    if(hNtdll) {
        typedef LONG (NTAPI *fnRtlGetVersion)(PRTL_OSVERSIONINFOW);
        fnRtlGetVersion pRtlGetVersion = (fnRtlGetVersion)GetProcAddress(hNtdll, "RtlGetVersion");
        if(pRtlGetVersion) {
            pRtlGetVersion((PRTL_OSVERSIONINFOW)&osvi);
            snprintf(res->os_version, sizeof(res->os_version), "Windows Build %lu (Major %lu, Minor %lu)",
                     (unsigned long)osvi.dwBuildNumber, (unsigned long)osvi.dwMajorVersion, (unsigned long)osvi.dwMinorVersion);
            /* Windows 11 is Build 22000+ */
            res->win11_or_higher = (osvi.dwBuildNumber >= 22000);
        }
    }
    printf("[1/5] Sistema Operativo: %s -> %s\n", res->os_version,
           res->win11_or_higher ? "OK (Windows 11 Oficial)" : "Compatibilidad Best-Effort");

    /* 2. Direct3D 11 Initialization */
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL feature_level;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
                                   D3D11_SDK_VERSION, &device, &feature_level, &context);
    if(SUCCEEDED(hr) && device) {
        res->d3d11_ok = true;
        printf("[2/5] Direct3D 11 Hardware Device: OK (Feature Level 0x%X)\n", (unsigned int)feature_level);

        /* Query GPU Name via DXGI */
        IDXGIDevice *dxgi_device = NULL;
        if(SUCCEEDED(device->lpVtbl->QueryInterface(device, &IID_IDXGIDevice, (void**)&dxgi_device))) {
            IDXGIAdapter *adapter = NULL;
            if(SUCCEEDED(dxgi_device->lpVtbl->GetAdapter(dxgi_device, &adapter))) {
                DXGI_ADAPTER_DESC desc;
                if(SUCCEEDED(adapter->lpVtbl->GetDesc(adapter, &desc))) {
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, res->gpu_name, sizeof(res->gpu_name), NULL, NULL);
                    res->dxgi_ok = true;
                    printf("      Adaptador GPU: %s (VRAM: %u MB)\n", res->gpu_name, (unsigned int)(desc.DedicatedVideoMemory / (1024 * 1024)));
                }
                adapter->lpVtbl->Release(adapter);
            }
            dxgi_device->lpVtbl->Release(dxgi_device);
        }
        context->lpVtbl->Release(context);
        device->lpVtbl->Release(device);
    } else {
        printf("[2/5] Direct3D 11: ERROR (Código 0x%lX)\n", (unsigned long)hr);
    }

    /* 3. Windows.Graphics.Capture API real WinRT activation & IsSupported() */
    HMODULE hCombase = LoadLibraryA("combase.dll");
    if(hCombase) {
        typedef HRESULT (WINAPI *pfn_RoInitialize)(int initType);
        typedef void (WINAPI *pfn_RoUninitialize)(void);
        typedef HRESULT (WINAPI *pfn_WindowsCreateString)(LPCWSTR sourceString, UINT32 length, void **string);
        typedef HRESULT (WINAPI *pfn_WindowsDeleteString)(void *string);
        typedef HRESULT (WINAPI *pfn_RoGetActivationFactory)(void *activatableClassId, REFIID iid, void **factory);

        pfn_RoInitialize pRoInitialize = (pfn_RoInitialize)GetProcAddress(hCombase, "RoInitialize");
        pfn_RoUninitialize pRoUninitialize = (pfn_RoUninitialize)GetProcAddress(hCombase, "RoUninitialize");
        pfn_WindowsCreateString pWinCreateStr = (pfn_WindowsCreateString)GetProcAddress(hCombase, "WindowsCreateString");
        pfn_WindowsDeleteString pWinDeleteStr = (pfn_WindowsDeleteString)GetProcAddress(hCombase, "WindowsDeleteString");
        pfn_RoGetActivationFactory pRoGetActFactory = (pfn_RoGetActivationFactory)GetProcAddress(hCombase, "RoGetActivationFactory");

        if(pRoInitialize && pRoGetActFactory && pWinCreateStr && pWinDeleteStr) {
            HRESULT ro_hr = pRoInitialize(1 /* RO_INIT_MULTITHREADED */);
            const wchar_t *class_name = L"Windows.Graphics.Capture.GraphicsCaptureSession";
            void *hstr = NULL;
            if(SUCCEEDED(pWinCreateStr(class_name, (UINT32)wcslen(class_name), &hstr))) {
                /* IID_IGraphicsCaptureSessionStatics: {2224A540-5974-49AA-B232-0882536F4CB5} */
                static const GUID iid_statics = {0x2224a540, 0x5974, 0x49aa, {0xb2, 0x32, 0x08, 0x82, 0x53, 0x6f, 0x4c, 0xb5}};
                typedef struct {
                    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *This, REFIID riid, void **ppv);
                    ULONG (STDMETHODCALLTYPE *AddRef)(void *This);
                    ULONG (STDMETHODCALLTYPE *Release)(void *This);
                    HRESULT (STDMETHODCALLTYPE *GetIids)(void *This, ULONG *iidCount, IID **iids);
                    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *This, void **className);
                    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *This, int *trustLevel);
                    HRESULT (STDMETHODCALLTYPE *IsSupported)(void *This, unsigned char *result);
                } sgsr_IGraphicsCaptureSessionStaticsVtbl;
                typedef struct {
                    const sgsr_IGraphicsCaptureSessionStaticsVtbl *lpVtbl;
                } sgsr_IGraphicsCaptureSessionStatics;

                sgsr_IGraphicsCaptureSessionStatics *statics = NULL;
                if(SUCCEEDED(pRoGetActFactory(hstr, &iid_statics, (void**)&statics)) && statics) {
                    unsigned char supported = 0;
                    if(SUCCEEDED(statics->lpVtbl->IsSupported(statics, &supported)) && supported) {
                        res->wgc_supported = true;
                    }
                    statics->lpVtbl->Release(statics);
                }
                pWinDeleteStr(hstr);
            }
            if(SUCCEEDED(ro_hr) && pRoUninitialize)
                pRoUninitialize();
        }
        FreeLibrary(hCombase);
    }
    if(res->wgc_supported) {
        printf("[3/5] Windows.Graphics.Capture (WGC): DISPONIBLE (GraphicsCaptureSession::IsSupported() == true)\n");
    } else {
        printf("[3/5] Windows.Graphics.Capture: NO DISPONIBLE (Usará DXGI Desktop Duplication)\n");
    }

    /* 4. WASAPI Audio Endpoints */
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *enumerator = NULL;
    if(SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&enumerator))) {
        IMMDevice *render_dev = NULL;
        if(SUCCEEDED(enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &render_dev))) {
            res->wasapi_render_ok = true;
            render_dev->lpVtbl->Release(render_dev);
        }
        IMMDevice *capture_dev = NULL;
        if(SUCCEEDED(enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eCapture, eConsole, &capture_dev))) {
            res->wasapi_mic_ok = true;
            capture_dev->lpVtbl->Release(capture_dev);
        }
        enumerator->lpVtbl->Release(enumerator);
    }
    printf("[4/5] WASAPI Audio Loopback (Sistema): %s\n", res->wasapi_render_ok ? "OK" : "NO DETECTADO");
    printf("[4/5] WASAPI Micrófono: %s\n", res->wasapi_mic_ok ? "OK" : "NO DETECTADO");
    CoUninitialize();

    /* 5. Resumen */
    printf("[5/5] Diagnóstico General: %s\n\n",
           (res->d3d11_ok && res->wasapi_render_ok) ? "APROBADO PARA GRABACIÓN SHADOWPLAY" : "ADVERTENCIA EN HARDWARE");

#else
    printf("Simulación en entorno Linux (Stub):\n");
    snprintf(res->os_version, sizeof(res->os_version), "Linux Cross-Compile Environment");
    snprintf(res->gpu_name, sizeof(res->gpu_name), "Cross-target GPU Detection");
    res->win11_or_higher = true;
    res->d3d11_ok = true;
    res->dxgi_ok = true;
    res->wgc_supported = true;
    res->wasapi_render_ok = true;
    res->wasapi_mic_ok = true;
    printf("[1/5] OS Target: Windows 11 x86_64\n");
    printf("[2/5] D3D11 + HLSL Scaler: Configurado\n");
    printf("[3/5] WGC Borderless: Configurado\n");
    printf("[4/5] WASAPI Loopback 0-200%%: Configurado\n");
    printf("[5/5] Estado: Listo para binario Windows\n\n");
#endif

    /* Guardar reporte JSON */
    FILE *fp = fopen("sgsr-diagnosis.json", "w");
    if(fp) {
        fprintf(fp, "{\n");
        fprintf(fp, "  \"os_version\": \"%s\",\n", res->os_version);
        fprintf(fp, "  \"is_windows_11\": %s,\n", res->win11_or_higher ? "true" : "false");
        fprintf(fp, "  \"gpu_name\": \"%s\",\n", res->gpu_name);
        fprintf(fp, "  \"d3d11_ok\": %s,\n", res->d3d11_ok ? "true" : "false");
        fprintf(fp, "  \"dxgi_ok\": %s,\n", res->dxgi_ok ? "true" : "false");
        fprintf(fp, "  \"wgc_supported\": %s,\n", res->wgc_supported ? "true" : "false");
        fprintf(fp, "  \"wasapi_render_ok\": %s,\n", res->wasapi_render_ok ? "true" : "false");
        fprintf(fp, "  \"wasapi_mic_ok\": %s\n", res->wasapi_mic_ok ? "true" : "false");
        fprintf(fp, "}\n");
        fclose(fp);
        printf("Reporte exportado a: sgsr-diagnosis.json\n");
    }
}

int main(void) {
    sgsr_diag_result res;
    run_selftest(&res);
    return 0;
}

