#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../common/snow_config.hpp"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kOverlayClassName[] = L"SnowfallOverlay_MonitorWindow";
constexpr wchar_t kTrayClassName[] = L"SnowfallOverlay_TrayHost";
constexpr wchar_t kMutexName[] = L"Local\\SnowfallOverlay_SingleInstance_v1";
constexpr wchar_t kAutostartRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kAutostartValueName[] = L"SnowfallOverlay";

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_DISPLAY_REBUILD = WM_APP + 2;
constexpr UINT WM_FS_CHECK_NOW = WM_APP + 3;

constexpr UINT_PTR TIMER_FS_POLL = 1;
constexpr UINT_PTR TIMER_FS_DEBOUNCE = 2;

enum MenuId : UINT {
    IDM_STATUS = 1000,
    IDM_TOGGLE_PAUSE = 1001,
    IDM_DENSITY_LIGHT = 1010,
    IDM_DENSITY_MEDIUM = 1011,
    IDM_DENSITY_HEAVY = 1012,
    IDM_SPEED_SLOW = 1020,
    IDM_SPEED_NORMAL = 1021,
    IDM_SPEED_FAST = 1022,
    IDM_OPACITY_SOFT = 1030,
    IDM_OPACITY_NORMAL = 1031,
    IDM_OPACITY_BRIGHT = 1032,
    IDM_TOGGLE_WIND = 1040,
    IDM_TOGGLE_AUTOSTART = 1050,
    IDM_EXIT = 1099
};

struct UiStrings {
    const wchar_t* tooltip;
    const wchar_t* statusPaused;
    const wchar_t* statusFullscreen;
    const wchar_t* statusActive;
    const wchar_t* statusSomeHidden;
    const wchar_t* resume;
    const wchar_t* pause;
    const wchar_t* intensity;
    const wchar_t* light;
    const wchar_t* medium;
    const wchar_t* heavy;
    const wchar_t* speed;
    const wchar_t* slow;
    const wchar_t* normal;
    const wchar_t* fast;
    const wchar_t* brightness;
    const wchar_t* soft55;
    const wchar_t* normal80;
    const wchar_t* bright100;
    const wchar_t* wind;
    const wchar_t* autostart;
    const wchar_t* exitApp;
    const wchar_t* d3dError;
};

const UiStrings kStringsEn = {
    L"Snowfall Overlay",
    L"Status: paused",
    L"Status: hidden (fullscreen app)",
    L"Status: active",
    L" [some screens hidden]",
    L"Resume Snow",
    L"Pause",
    L"Intensity",
    L"Light",
    L"Medium",
    L"Heavy",
    L"Speed",
    L"Slow",
    L"Normal",
    L"Fast",
    L"Brightness",
    L"Subtle (55%)",
    L"Normal (80%)",
    L"Bright (100%)",
    L"Wind",
    L"Start with Windows",
    L"Exit",
    L"Failed to initialize Direct3D 11 / DirectComposition."
};

const UiStrings kStringsRu = {
    L"Snowfall Overlay",
    L"Статус: на паузе",
    L"Статус: скрыт (полноэкранный режим)",
    L"Статус: активно",
    L" [часть экранов скрыта]",
    L"Возобновить снег",
    L"Пауза",
    L"Интенсивность",
    L"Лёгкий",
    L"Средний",
    L"Снегопад",
    L"Скорость",
    L"Медленно",
    L"Обычно",
    L"Быстро",
    L"Яркость снега",
    L"Ненавязчивый (55%)",
    L"Обычный (80%)",
    L"Яркий (100%)",
    L"Ветер",
    L"Автозапуск с Windows",
    L"Выход",
    L"Не удалось инициализировать Direct3D 11 / DirectComposition."
};

const UiStrings& GetUiStrings() {
    LANGID lang = GetUserDefaultUILanguage();
    return (PRIMARYLANGID(lang) == LANG_RUSSIAN) ? kStringsRu : kStringsEn;
}

struct FrameConstants {
    float screenW;
    float screenH;
    float simTime;
    float windOffset;
    float speedMul;
    float opacityMul;
    float dpiScale;
    float pad;
};

struct MonitorOverlay {
    HMONITOR hMonitor = nullptr;
    RECT rcMonitor{};
    RECT rcWork{};
    int width = 0;
    int height = 0;
    int refreshHz = 60;
    bool isPrimary = false;
    float dpiScale = 1.0f;

    HWND hwnd = nullptr;
    ComPtr<IDXGIOutput> dxgiOutput;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;

    bool isFullscreenHidden = false;
    bool isWindowShown = false;
    std::atomic<bool> shouldRender{false};
};

const char* kSnowShaderSource = R"HLSL(struct FlakeData {
    float startX;
    float startY;
    float speedY;
    float sizePx;
    float swayAmp;
    float swayFreq;
    float phase;
    float alpha;
    float spinSpeed;
    float style;
    float pad0;
    float pad1;
};

StructuredBuffer<FlakeData> gFlakes : register(t0);

cbuffer FrameCB : register(b0) {
    float screenW;
    float screenH;
    float simTime;
    float windOffset;
    float speedMul;
    float opacityMul;
    float dpiScale;
    float pad;
};

struct VSOut {
    float4 pos   : SV_POSITION;
    float2 uv    : TEXCOORD0;
    float  alpha : TEXCOORD1;
    float  style : TEXCOORD2;
    float  angle : TEXCOORD3;
};

static const float2 kQuadPos[6] = {
    float2(-1.0, -1.0),
    float2( 1.0, -1.0),
    float2(-1.0,  1.0),
    float2(-1.0,  1.0),
    float2( 1.0, -1.0),
    float2( 1.0,  1.0)
};

VSOut VSMain(uint vertId : SV_VertexID, uint instId : SV_InstanceID) {
    FlakeData f = gFlakes[instId];

    float size = f.sizePx * dpiScale;
    float margin = size + 4.0;
    float totalH = screenH + margin * 2.0;
    float totalW = screenW + margin * 2.0;

    float yNorm = frac(f.startY + (simTime * f.speedY * speedMul * dpiScale) / max(totalH, 1.0));
    float y = yNorm * totalH - margin;

    float depthFactor = saturate((f.sizePx - 2.0) / 13.0);
    float windPx = windOffset * (0.45 + 0.85 * depthFactor) * dpiScale;
    float flutterPx = sin(simTime * f.swayFreq + f.phase) * f.swayAmp * dpiScale;
    float xRaw = f.startX * totalW + windPx + flutterPx;
    float x = fmod(xRaw, totalW);
    if (x < 0.0) x += totalW;
    x -= margin;

    float2 corner = kQuadPos[vertId];
    float2 px = float2(x, y) + corner * (size * 0.5);

    float2 ndc;
    ndc.x = (px.x / max(screenW, 1.0)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(screenH, 1.0)) * 2.0;

    float edgeFade = smoothstep(-margin, size * 0.5, y) * smoothstep(screenH + margin, screenH - size * 0.5, y);

    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.uv = corner;
    o.alpha = f.alpha * opacityMul * edgeFade;
    o.style = f.style;
    o.angle = f.phase + simTime * f.spinSpeed;
    return o;
}

float4 PSMain(VSOut i) : SV_TARGET {
    float r = length(i.uv);
    if (r > 1.0) discard;

    float softDisc = exp(-r * r * 3.8) * smoothstep(1.0, 0.25, r);

    float ca = cos(i.angle);
    float sa = sin(i.angle);
    float2 p = float2(i.uv.x * ca - i.uv.y * sa, i.uv.x * sa + i.uv.y * ca);
    float theta = atan2(p.y, p.x);
    float rays = pow(abs(cos(theta * 3.0)), 6.0);
    float star = saturate(exp(-r * r * 7.5) + rays * smoothstep(1.0, 0.12, r) * 0.65 * smoothstep(0.05, 0.25, r));

    float shape = lerp(softDisc, max(softDisc * 0.72, star), i.style);
    float a = saturate(shape * i.alpha);

    float3 col = lerp(float3(0.80, 0.91, 1.0), float3(1.0, 1.0, 1.0), smoothstep(0.20, 0.72, shape));
    return float4(col * a, a);
}

)HLSL";

struct AppState {
    HINSTANCE hInst = nullptr;
    HWND trayHwnd = nullptr;
    NOTIFYICONDATAW nid{};
    HICON trayIcon = nullptr;
    HWINEVENTHOOK hookForeground = nullptr;
    HWINEVENTHOOK hookLocation = nullptr;
    HWINEVENTHOOK hookMinimize = nullptr;
    HPOWERNOTIFY powerNotify = nullptr;

    snow::Config config;
    std::atomic<bool> running{true};
    std::atomic<bool> displayOff{false};
    std::atomic<bool> screenLocked{false};
    std::atomic<bool> anyMonitorVisible{false};
    std::atomic<int> currentFps{0};
    std::atomic<bool> anyFullscreenHidden{false};
    std::atomic<bool> allFullscreenHidden{false};

    std::atomic<float> speedMul{0.65f};
    std::atomic<float> opacityMul{0.55f};
    std::atomic<int> baseFlakes{280};
    std::atomic<bool> windEnabled{true};
    std::atomic<bool> paused{false};

    std::mutex renderMutex;
    HANDLE wakeEvent = nullptr;
    std::thread renderThread;

    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<ID3D11DeviceContext> d3dContext;
    ComPtr<IDXGIFactory2> dxgiFactory;
    ComPtr<IDCompositionDevice> dcompDevice;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> flakeBuffer;
    ComPtr<ID3D11ShaderResourceView> flakeSrv;
    ComPtr<ID3D11Buffer> frameCb;
    ComPtr<ID3D11BlendState> blendState;
    ComPtr<ID3D11RasterizerState> rastState;

    std::vector<MonitorOverlay*> monitors;
};

AppState* gApp = nullptr;

std::wstring GetConfigPath() {
    wchar_t localAppData[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    std::wstring dir;
    if (len > 0 && len < MAX_PATH) {
        dir = std::wstring(localAppData) + L"\\SnowfallOverlay";
    } else {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        dir = exePath;
        size_t pos = dir.find_last_of(L"\\/");
        if (pos != std::wstring::npos) dir.resize(pos);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

void LoadConfig(snow::Config& cfg) {
    std::wstring path = GetConfigPath();
    cfg.densityLevel = std::clamp<int>(GetPrivateProfileIntW(L"Snow", L"Density", 1, path.c_str()), 0, 2);
    cfg.speedLevel = std::clamp<int>(GetPrivateProfileIntW(L"Snow", L"Speed", 0, path.c_str()), 0, 2);
    cfg.opacityLevel = std::clamp<int>(GetPrivateProfileIntW(L"Snow", L"Opacity", 0, path.c_str()), 0, 2);
    cfg.windEnabled = GetPrivateProfileIntW(L"Snow", L"Wind", 1, path.c_str()) != 0;
    cfg.paused = false;
}

void SaveConfig(const snow::Config& cfg) {
    std::wstring path = GetConfigPath();
    WritePrivateProfileStringW(L"Snow", L"Density", std::to_wstring(cfg.densityLevel).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Snow", L"Speed", std::to_wstring(cfg.speedLevel).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Snow", L"Opacity", std::to_wstring(cfg.opacityLevel).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Snow", L"Wind", cfg.windEnabled ? L"1" : L"0", path.c_str());
}

void SyncConfigAtomics(AppState& app) {
    app.speedMul.store(app.config.SpeedMultiplier(), std::memory_order_relaxed);
    app.opacityMul.store(app.config.OpacityMultiplier(), std::memory_order_relaxed);
    app.baseFlakes.store(app.config.BaseFlakeCount(), std::memory_order_relaxed);
    app.windEnabled.store(app.config.windEnabled, std::memory_order_relaxed);
    app.paused.store(app.config.paused, std::memory_order_relaxed);
}

bool IsAutostartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAutostartRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG res = RegQueryValueExW(hKey, kAutostartValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS && type == REG_SZ && size > sizeof(wchar_t);
}

void SetAutostartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAutostartRegPath, 0, KEY_WRITE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring quoted = L"\"" + std::wstring(exePath) + L"\"";
        RegSetValueExW(
            hKey,
            kAutostartValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(quoted.c_str()),
            static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t))
        );
    } else {
        RegDeleteValueW(hKey, kAutostartValueName);
    }
    RegCloseKey(hKey);
}

HICON CreateSnowflakeIcon() {
    constexpr int W = 32;
    constexpr int H = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = W;
    bi.bV5Height = -H;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) return LoadIconW(nullptr, IDI_APPLICATION);

    auto* px = static_cast<uint32_t*>(bits);
    constexpr float cx = (W - 1) * 0.5f;
    constexpr float cy = (H - 1) * 0.5f;
    constexpr float pi = 3.1415926535f;

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float dx = (x - cx) / 14.0f;
            float dy = (y - cy) / 14.0f;
            float r = std::sqrt(dx * dx + dy * dy);
            float a = 0.0f;

            if (r <= 1.05f) {
                float theta = std::atan2(dy, dx);
                float sector = std::fmod(theta + pi, pi / 3.0f) - (pi / 6.0f);
                float spokeDist = std::abs(std::sin(sector)) * r;
                float mainSpoke = std::clamp(1.0f - (spokeDist - 0.055f) / 0.09f, 0.0f, 1.0f) *
                                  std::clamp(1.0f - (r - 0.85f) / 0.16f, 0.0f, 1.0f);

                float along = std::cos(sector) * r;
                float perp = std::abs(std::sin(sector)) * r;
                float branchLine = std::abs((along - 0.45f) - perp * 0.9f);
                float branch = std::clamp(1.0f - (branchLine - 0.045f) / 0.08f, 0.0f, 1.0f) *
                               (along > 0.42f && along < 0.80f && perp < 0.34f ? 1.0f : 0.0f);

                float center = std::clamp(1.0f - (r - 0.16f) / 0.12f, 0.0f, 1.0f);
                float glow = std::exp(-r * r * 3.0f) * 0.35f;

                a = std::clamp(std::max({mainSpoke, branch, center}) + glow, 0.0f, 1.0f);
            }

            uint8_t alpha = static_cast<uint8_t>(a * 255.0f);
            uint8_t rCol = static_cast<uint8_t>(215 + 40 * a);
            uint8_t gCol = static_cast<uint8_t>(238 + 17 * a);
            uint8_t bCol = 255;
            px[y * W + x] = (static_cast<uint32_t>(alpha) << 24) |
                            (static_cast<uint32_t>(rCol) << 16) |
                            (static_cast<uint32_t>(gCol) << 8) |
                            static_cast<uint32_t>(bCol);
        }
    }

    HBITMAP hMask = CreateBitmap(W, H, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

bool InitD3DResources(AppState& app) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL achieved{};

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &app.d3dDevice, &achieved, &app.d3dContext
    );
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &app.d3dDevice, &achieved, &app.d3dContext
        );
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(app.d3dDevice.As(&dxgiDevice))) return false;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&app.dxgiFactory)))) return false;
    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&app.dcompDevice)))) return false;

    ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
    hr = D3DCompile(
        kSnowShaderSource, std::strlen(kSnowShaderSource), nullptr, nullptr, nullptr,
        "VSMain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errBlob
    );
    if (FAILED(hr)) return false;

    hr = D3DCompile(
        kSnowShaderSource, std::strlen(kSnowShaderSource), nullptr, nullptr, nullptr,
        "PSMain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &errBlob
    );
    if (FAILED(hr)) return false;

    if (FAILED(app.d3dDevice->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &app.vs))) {
        return false;
    }
    if (FAILED(app.d3dDevice->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &app.ps))) {
        return false;
    }

    auto flakes = snow::GenerateFlakes(snow::kMaxFlakesPerMonitor);

    D3D11_BUFFER_DESC sbDesc{};
    sbDesc.ByteWidth = static_cast<UINT>(flakes.size() * sizeof(snow::FlakeData));
    sbDesc.Usage = D3D11_USAGE_IMMUTABLE;
    sbDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sbDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    sbDesc.StructureByteStride = sizeof(snow::FlakeData);

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = flakes.data();
    if (FAILED(app.d3dDevice->CreateBuffer(&sbDesc, &initData, &app.flakeBuffer))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_UNKNOWN;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srvDesc.Buffer.FirstElement = 0;
    srvDesc.Buffer.NumElements = snow::kMaxFlakesPerMonitor;
    if (FAILED(app.d3dDevice->CreateShaderResourceView(app.flakeBuffer.Get(), &srvDesc, &app.flakeSrv))) {
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(FrameConstants);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(app.d3dDevice->CreateBuffer(&cbDesc, nullptr, &app.frameCb))) return false;

    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(app.d3dDevice->CreateBlendState(&blendDesc, &app.blendState))) return false;

    D3D11_RASTERIZER_DESC rastDesc{};
    rastDesc.FillMode = D3D11_FILL_SOLID;
    rastDesc.CullMode = D3D11_CULL_NONE;
    rastDesc.DepthClipEnable = FALSE;
    if (FAILED(app.d3dDevice->CreateRasterizerState(&rastDesc, &app.rastState))) return false;

    return true;
}

void DestroyMonitorOverlays(AppState& app) {
    std::lock_guard<std::mutex> lock(app.renderMutex);
    for (MonitorOverlay* m : app.monitors) {
        if (!m) continue;
        m->shouldRender.store(false, std::memory_order_relaxed);
        m->rtv.Reset();
        m->dcompVisual.Reset();
        m->dcompTarget.Reset();
        m->swapChain.Reset();
        m->dxgiOutput.Reset();
        if (m->hwnd) {
            DestroyWindow(m->hwnd);
            m->hwnd = nullptr;
        }
        delete m;
    }
    app.monitors.clear();
    if (app.dcompDevice) app.dcompDevice->Commit();
    app.anyMonitorVisible.store(false, std::memory_order_relaxed);
}

BOOL CALLBACK EnumMonitorsProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<std::pair<HMONITOR, MONITORINFOEXW>>*>(lParam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        list->push_back({hMon, mi});
    }
    return TRUE;
}

ComPtr<IDXGIOutput> FindDxgiOutputForMonitor(ID3D11Device* d3dDevice, HMONITOR hMon) {
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    if (!d3dDevice || FAILED(d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) ||
        FAILED(dxgiDevice->GetAdapter(&adapter))) {
        return nullptr;
    }
    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIOutput> output;
        if (adapter->EnumOutputs(i, &output) == DXGI_ERROR_NOT_FOUND) break;
        if (!output) continue;
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == hMon) {
            return output;
        }
    }
    return nullptr;
}

void RebuildMonitorOverlays(AppState& app) {
    DestroyMonitorOverlays(app);

    std::vector<std::pair<HMONITOR, MONITORINFOEXW>> found;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorsProc, reinterpret_cast<LPARAM>(&found));

    std::lock_guard<std::mutex> lock(app.renderMutex);

    for (const auto& [hMon, mi] : found) {
        int w = mi.rcMonitor.right - mi.rcMonitor.left;
        int h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (w <= 0 || h <= 0) continue;

        auto* m = new MonitorOverlay();
        m->hMonitor = hMon;
        m->rcMonitor = mi.rcMonitor;
        m->rcWork = mi.rcWork;
        m->width = w;
        m->height = h;
        m->isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
            dm.dmDisplayFrequency >= 15 && dm.dmDisplayFrequency <= 500) {
            m->refreshHz = static_cast<int>(dm.dmDisplayFrequency);
        } else {
            m->refreshHz = 60;
        }
        m->dxgiOutput = FindDxgiOutputForMonitor(app.d3dDevice.Get(), hMon);

        DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT |
                        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        m->hwnd = CreateWindowExW(
            exStyle, kOverlayClassName, L"", WS_POPUP,
            mi.rcMonitor.left, mi.rcMonitor.top, w, h,
            nullptr, nullptr, app.hInst, nullptr
        );
        if (!m->hwnd) {
            delete m;
            continue;
        }

        UINT dpi = GetDpiForWindow(m->hwnd);
        m->dpiScale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;

        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.Width = static_cast<UINT>(w);
        scDesc.Height = static_cast<UINT>(h);
        scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scDesc.Stereo = FALSE;
        scDesc.SampleDesc.Count = 1;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount = 2;
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

        if (FAILED(app.dxgiFactory->CreateSwapChainForComposition(app.d3dDevice.Get(), &scDesc, nullptr, &m->swapChain))) {
            DestroyWindow(m->hwnd);
            delete m;
            continue;
        }

        ComPtr<ID3D11Texture2D> backBuffer;
        if (FAILED(m->swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
            FAILED(app.d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, &m->rtv))) {
            DestroyWindow(m->hwnd);
            delete m;
            continue;
        }

        if (FAILED(app.dcompDevice->CreateTargetForHwnd(m->hwnd, TRUE, &m->dcompTarget)) ||
            FAILED(app.dcompDevice->CreateVisual(&m->dcompVisual)) ||
            FAILED(m->dcompVisual->SetContent(m->swapChain.Get())) ||
            FAILED(m->dcompTarget->SetRoot(m->dcompVisual.Get()))) {
            DestroyWindow(m->hwnd);
            delete m;
            continue;
        }

        const float clearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        app.d3dContext->ClearRenderTargetView(m->rtv.Get(), clearColor);
        m->swapChain->Present(0, 0);

        app.monitors.push_back(m);
    }

    if (app.dcompDevice) app.dcompDevice->Commit();
}

bool IsIgnoredShellOrDesktopClass(const wchar_t* cls) {
    static const wchar_t* const kIgnored[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow", L"EdgeUiInputTopWndClass", L"EdgeUiInputWndClass",
        L"MultitaskingViewFrame", L"ForegroundStaging", L"DummyDWMListenerWindow",
        L"SysShadow", L"TaskListThumbnailWnd"
    };
    for (const wchar_t* name : kIgnored) {
        if (wcscmp(cls, name) == 0) return true;
    }
    return false;
}

bool IsWorkstationLocked() {
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!hDesk) return true;
    wchar_t name[128]{};
    DWORD needed = 0;
    bool locked = false;
    if (GetUserObjectInformationW(hDesk, UOI_NAME, name, sizeof(name), &needed)) {
        if (_wcsicmp(name, L"Default") != 0) locked = true;
    }
    CloseDesktop(hDesk);
    return locked;
}

struct FullscreenScanCtx {
    DWORD selfPid = 0;
    std::vector<MonitorOverlay*>* monitors = nullptr;
    std::vector<int> state;
};

BOOL CALLBACK EnumWindowsFullscreenProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<FullscreenScanCtx*>(lParam);

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->selfPid) return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TRANSPARENT) && (exStyle & WS_EX_LAYERED)) return TRUE;
    if ((exStyle & WS_EX_TOOLWINDOW) && (exStyle & WS_EX_NOACTIVATE)) return TRUE;

    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (IsIgnoredShellOrDesktopClass(cls)) return TRUE;

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(hwnd, &rc)) return TRUE;
    }

    if ((rc.right - rc.left) < 120 || (rc.bottom - rc.top) < 120) return TRUE;

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    bool zoomed = IsZoomed(hwnd) != FALSE;

    bool allDecided = true;
    for (size_t i = 0; i < ctx->monitors->size(); ++i) {
        if (ctx->state[i] != 0) continue;
        allDecided = false;

        MonitorOverlay* m = (*ctx->monitors)[i];
        const RECT& mr = m->rcMonitor;
        const RECT& wr = m->rcWork;

        RECT inter{};
        if (!IntersectRect(&inter, &rc, &mr)) continue;

        constexpr int tol = 2;
        bool coversFullMonitor =
            rc.left <= mr.left + tol &&
            rc.top <= mr.top + tol &&
            rc.right >= mr.right - tol &&
            rc.bottom >= mr.bottom - tol;

        if (coversFullMonitor) {
            bool taskbarAutoHidden =
                (wr.left <= mr.left + 2) && (wr.top <= mr.top + 2) &&
                (wr.right >= mr.right - 2) && (wr.bottom >= mr.bottom - 2);
            bool hasStandardFrame = (style & WS_CAPTION) == WS_CAPTION && (style & WS_THICKFRAME) == WS_THICKFRAME;

            ctx->state[i] = (zoomed && taskbarAutoHidden && hasStandardFrame) ? 2 : 1;
            continue;
        }

        int interW = inter.right - inter.left;
        int interH = inter.bottom - inter.top;
        int workW = wr.right - wr.left;
        int workH = wr.bottom - wr.top;
        if (zoomed && interW >= workW - 8 && interH >= workH - 8) {
            ctx->state[i] = 2;
        }
    }

    return allDecided ? FALSE : TRUE;
}

void UpdateOverlayVisibility(AppState& app) {
    bool locked = IsWorkstationLocked();
    app.screenLocked.store(locked, std::memory_order_relaxed);
    bool globallyPaused = app.config.paused || app.displayOff.load(std::memory_order_relaxed) || locked;

    FullscreenScanCtx ctx;
    ctx.selfPid = GetCurrentProcessId();
    ctx.monitors = &app.monitors;
    ctx.state.assign(app.monitors.size(), 0);

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE) {
            HWND fg = GetForegroundWindow();
            HMONITOR fgMon = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : nullptr;
            bool matched = false;
            for (size_t i = 0; i < app.monitors.size(); ++i) {
                if (fgMon && app.monitors[i]->hMonitor == fgMon) {
                    ctx.state[i] = 1;
                    matched = true;
                }
            }
            if (!matched) std::fill(ctx.state.begin(), ctx.state.end(), 1);
        }
    }

    if (!globallyPaused && !app.monitors.empty()) {
        EnumWindows(EnumWindowsFullscreenProc, reinterpret_cast<LPARAM>(&ctx));
    }

    bool anyVisible = false;
    bool anyFs = false;
    bool allFs = !app.monitors.empty();

    for (size_t i = 0; i < app.monitors.size(); ++i) {
        MonitorOverlay* m = app.monitors[i];
        bool fsHidden = (ctx.state[i] == 1);
        m->isFullscreenHidden = fsHidden;
        if (fsHidden) anyFs = true;
        else allFs = false;

        bool wantShow = !globallyPaused && !fsHidden;
        m->shouldRender.store(wantShow, std::memory_order_relaxed);
        if (wantShow) anyVisible = true;

        if (wantShow && !m->isWindowShown) {
            SetWindowPos(
                m->hwnd, HWND_TOPMOST,
                m->rcMonitor.left, m->rcMonitor.top, m->width, m->height,
                SWP_NOACTIVATE | SWP_SHOWWINDOW
            );
            m->isWindowShown = true;
        } else if (!wantShow && m->isWindowShown) {
            ShowWindow(m->hwnd, SW_HIDE);
            m->isWindowShown = false;
        }
    }

    app.anyFullscreenHidden.store(anyFs, std::memory_order_relaxed);
    app.allFullscreenHidden.store(allFs, std::memory_order_relaxed);
    bool wasVisible = app.anyMonitorVisible.exchange(anyVisible, std::memory_order_acq_rel);

    if (anyVisible && !wasVisible && app.wakeEvent) SetEvent(app.wakeEvent);
    if (!anyVisible) app.currentFps.store(0, std::memory_order_relaxed);
}

void RenderLoop(AppState* app) {
    HANDLE hiResTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS
    );

    LARGE_INTEGER qpf{};
    QueryPerformanceFrequency(&qpf);
    const double invFreq = 1.0 / static_cast<double>(qpf.QuadPart);

    LARGE_INTEGER prevTick{};
    QueryPerformanceCounter(&prevTick);

    double simTime = 0.0;
    double windOffset = 0.0;
    double fpsAccumTime = 0.0;
    int fpsFrames = 0;

    while (app->running.load(std::memory_order_acquire)) {
        if (!app->anyMonitorVisible.load(std::memory_order_acquire)) {
            WaitForSingleObject(app->wakeEvent, INFINITE);
            QueryPerformanceCounter(&prevTick);
            fpsAccumTime = 0.0;
            fpsFrames = 0;
            continue;
        }

        ComPtr<IDXGIOutput> fastestOutput;
        int primaryHz = 60;
        int maxActiveHz = 60;
        bool hasActive = false;
        {
            std::lock_guard<std::mutex> lock(app->renderMutex);
            for (MonitorOverlay* m : app->monitors) {
                if (!m) continue;
                if (m->isPrimary) primaryHz = m->refreshHz;
                if (!m->shouldRender.load(std::memory_order_relaxed)) continue;
                if (!hasActive || m->refreshHz > maxActiveHz) {
                    maxActiveHz = m->refreshHz;
                    fastestOutput = m->dxgiOutput;
                    hasActive = true;
                }
            }
        }

        HRESULT flushHr = S_OK;
        if (fastestOutput && maxActiveHz > primaryHz) {
            flushHr = fastestOutput->WaitForVBlank();
        } else {
            flushHr = DwmFlush();
        }
        LARGE_INTEGER afterFlush{};
        QueryPerformanceCounter(&afterFlush);

        double frameElapsedMs = static_cast<double>(afterFlush.QuadPart - prevTick.QuadPart) * invFreq * 1000.0;
        if (FAILED(flushHr) || frameElapsedMs < 1.0) {
            int fallbackHz = std::clamp(maxActiveHz, 15, 480);
            if (hiResTimer) {
                LARGE_INTEGER due{};
                due.QuadPart = -static_cast<LONGLONG>(10000000.0 / static_cast<double>(fallbackHz));
                SetWaitableTimer(hiResTimer, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(hiResTimer, 100);
            } else {
                Sleep(std::max<DWORD>(1, static_cast<DWORD>(1000 / fallbackHz)));
            }
            QueryPerformanceCounter(&afterFlush);
        }

        double dt = static_cast<double>(afterFlush.QuadPart - prevTick.QuadPart) * invFreq;
        prevTick = afterFlush;

        dt = std::clamp(dt, 0.0, 0.1);

        simTime += dt;
        if (app->windEnabled.load(std::memory_order_relaxed)) {
            windOffset += snow::ComputeWindVelocity(simTime) * dt;
        }

        const float speedMul = app->speedMul.load(std::memory_order_relaxed);
        const float opacityMul = app->opacityMul.load(std::memory_order_relaxed);
        const int baseFlakes = app->baseFlakes.load(std::memory_order_relaxed);

        bool presentedAny = false;
        {
            std::lock_guard<std::mutex> lock(app->renderMutex);
            if (!app->running.load(std::memory_order_relaxed)) break;

            ID3D11DeviceContext* ctx = app->d3dContext.Get();
            const float clearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};

            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(app->vs.Get(), nullptr, 0);
            ctx->PSSetShader(app->ps.Get(), nullptr, 0);
            ID3D11ShaderResourceView* srvs[1] = {app->flakeSrv.Get()};
            ctx->VSSetShaderResources(0, 1, srvs);
            ctx->OMSetBlendState(app->blendState.Get(), blendFactor, 0xFFFFFFFF);
            ctx->RSSetState(app->rastState.Get());

            for (MonitorOverlay* m : app->monitors) {
                if (!m || !m->shouldRender.load(std::memory_order_relaxed)) continue;

                int count = snow::FlakeCountForScreen(baseFlakes, m->width, m->height);

                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(ctx->Map(app->frameCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    auto* cb = static_cast<FrameConstants*>(mapped.pData);
                    cb->screenW = static_cast<float>(m->width);
                    cb->screenH = static_cast<float>(m->height);
                    cb->simTime = static_cast<float>(simTime);
                    cb->windOffset = static_cast<float>(windOffset);
                    cb->speedMul = speedMul;
                    cb->opacityMul = opacityMul;
                    cb->dpiScale = m->dpiScale;
                    cb->pad = 0.0f;
                    ctx->Unmap(app->frameCb.Get(), 0);
                }

                ID3D11Buffer* cbs[1] = {app->frameCb.Get()};
                ctx->VSSetConstantBuffers(0, 1, cbs);

                D3D11_VIEWPORT vp{};
                vp.Width = static_cast<float>(m->width);
                vp.Height = static_cast<float>(m->height);
                vp.MaxDepth = 1.0f;
                ctx->RSSetViewports(1, &vp);

                ID3D11RenderTargetView* rtvs[1] = {m->rtv.Get()};
                ctx->OMSetRenderTargets(1, rtvs, nullptr);
                ctx->ClearRenderTargetView(m->rtv.Get(), clearColor);

                ctx->DrawInstanced(6, static_cast<UINT>(count), 0, 0);

                HRESULT hr = m->swapChain->Present(0, 0);
                if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                    PostMessageW(app->trayHwnd, WM_DISPLAY_REBUILD, 0, 0);
                }
                presentedAny = true;
            }

            if (presentedAny && app->dcompDevice) app->dcompDevice->Commit();
        }

        if (presentedAny) {
            fpsFrames++;
            fpsAccumTime += dt;
            if (fpsAccumTime >= 0.5) {
                app->currentFps.store(static_cast<int>(std::lround(fpsFrames / fpsAccumTime)), std::memory_order_relaxed);
                fpsFrames = 0;
                fpsAccumTime = 0.0;
            }
        }
    }

    if (hiResTimer) CloseHandle(hiResTimer);
}

void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
    if (!gApp || !gApp->trayHwnd) return;
    if (idObject != OBJID_WINDOW || !hwnd) return;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;

    if (event == EVENT_SYSTEM_FOREGROUND ||
        event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_SYSTEM_MINIMIZEEND) {
        PostMessageW(gApp->trayHwnd, WM_FS_CHECK_NOW, 0, 0);
    } else if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        SetTimer(gApp->trayHwnd, TIMER_FS_DEBOUNCE, 50, nullptr);
    }
}

void ShowTrayMenu(AppState& app) {
    const UiStrings& s = GetUiStrings();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    std::wstring statusText;
    if (app.config.paused) {
        statusText = s.statusPaused;
    } else if (app.allFullscreenHidden.load(std::memory_order_relaxed)) {
        statusText = s.statusFullscreen;
    } else {
        int fps = app.currentFps.load(std::memory_order_relaxed);
        statusText = s.statusActive;
        if (fps > 0) statusText += L" (" + std::to_wstring(fps) + L" FPS)";
        if (app.anyFullscreenHidden.load(std::memory_order_relaxed)) statusText += s.statusSomeHidden;
    }

    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, IDM_STATUS, statusText.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TOGGLE_PAUSE, app.config.paused ? s.resume : s.pause);

    HMENU densityMenu = CreatePopupMenu();
    AppendMenuW(densityMenu, MF_STRING | (app.config.densityLevel == 0 ? MF_CHECKED : 0), IDM_DENSITY_LIGHT, s.light);
    AppendMenuW(densityMenu, MF_STRING | (app.config.densityLevel == 1 ? MF_CHECKED : 0), IDM_DENSITY_MEDIUM, s.medium);
    AppendMenuW(densityMenu, MF_STRING | (app.config.densityLevel == 2 ? MF_CHECKED : 0), IDM_DENSITY_HEAVY, s.heavy);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(densityMenu), s.intensity);

    HMENU speedMenu = CreatePopupMenu();
    AppendMenuW(speedMenu, MF_STRING | (app.config.speedLevel == 0 ? MF_CHECKED : 0), IDM_SPEED_SLOW, s.slow);
    AppendMenuW(speedMenu, MF_STRING | (app.config.speedLevel == 1 ? MF_CHECKED : 0), IDM_SPEED_NORMAL, s.normal);
    AppendMenuW(speedMenu, MF_STRING | (app.config.speedLevel == 2 ? MF_CHECKED : 0), IDM_SPEED_FAST, s.fast);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(speedMenu), s.speed);

    HMENU opacityMenu = CreatePopupMenu();
    AppendMenuW(opacityMenu, MF_STRING | (app.config.opacityLevel == 0 ? MF_CHECKED : 0), IDM_OPACITY_SOFT, s.soft55);
    AppendMenuW(opacityMenu, MF_STRING | (app.config.opacityLevel == 1 ? MF_CHECKED : 0), IDM_OPACITY_NORMAL, s.normal80);
    AppendMenuW(opacityMenu, MF_STRING | (app.config.opacityLevel == 2 ? MF_CHECKED : 0), IDM_OPACITY_BRIGHT, s.bright100);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(opacityMenu), s.brightness);

    AppendMenuW(menu, MF_STRING | (app.config.windEnabled ? MF_CHECKED : 0), IDM_TOGGLE_WIND, s.wind);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (IsAutostartEnabled() ? MF_CHECKED : 0), IDM_TOGGLE_AUTOSTART, s.autostart);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, s.exitApp);

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app.trayHwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, app.trayHwnd, nullptr);
    PostMessageW(app.trayHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default: return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static UINT sTaskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg == sTaskbarCreatedMsg && gApp) {
        Shell_NotifyIconW(NIM_ADD, &gApp->nid);
        return 0;
    }

    switch (msg) {
        case WM_TRAYICON:
            if (gApp && (lParam == WM_RBUTTONUP || lParam == WM_LBUTTONUP || lParam == WM_CONTEXTMENU)) {
                ShowTrayMenu(*gApp);
            }
            return 0;

        case WM_COMMAND:
            if (!gApp) break;
            switch (LOWORD(wParam)) {
                case IDM_TOGGLE_PAUSE:
                    gApp->config.paused = !gApp->config.paused;
                    SyncConfigAtomics(*gApp);
                    UpdateOverlayVisibility(*gApp);
                    break;
                case IDM_DENSITY_LIGHT: gApp->config.densityLevel = 0; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_DENSITY_MEDIUM: gApp->config.densityLevel = 1; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_DENSITY_HEAVY: gApp->config.densityLevel = 2; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_SPEED_SLOW: gApp->config.speedLevel = 0; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_SPEED_NORMAL: gApp->config.speedLevel = 1; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_SPEED_FAST: gApp->config.speedLevel = 2; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_OPACITY_SOFT: gApp->config.opacityLevel = 0; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_OPACITY_NORMAL: gApp->config.opacityLevel = 1; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_OPACITY_BRIGHT: gApp->config.opacityLevel = 2; SyncConfigAtomics(*gApp); SaveConfig(gApp->config); break;
                case IDM_TOGGLE_WIND:
                    gApp->config.windEnabled = !gApp->config.windEnabled;
                    SyncConfigAtomics(*gApp);
                    SaveConfig(gApp->config);
                    break;
                case IDM_TOGGLE_AUTOSTART:
                    SetAutostartEnabled(!IsAutostartEnabled());
                    break;
                case IDM_EXIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;

        case WM_TIMER:
            if (!gApp) break;
            if (wParam == TIMER_FS_DEBOUNCE) {
                KillTimer(hwnd, TIMER_FS_DEBOUNCE);
                UpdateOverlayVisibility(*gApp);
            } else if (wParam == TIMER_FS_POLL) {
                UpdateOverlayVisibility(*gApp);
            }
            return 0;

        case WM_FS_CHECK_NOW:
            if (gApp) UpdateOverlayVisibility(*gApp);
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DISPLAY_REBUILD:
            if (gApp) {
                RebuildMonitorOverlays(*gApp);
                UpdateOverlayVisibility(*gApp);
            }
            return 0;

        case WM_POWERBROADCAST:
            if (gApp && wParam == PBT_POWERSETTINGCHANGE && lParam) {
                const auto* pbs = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
                if (pbs->PowerSetting == GUID_CONSOLE_DISPLAY_STATE && pbs->DataLength >= sizeof(DWORD)) {
                    DWORD state = *reinterpret_cast<const DWORD*>(pbs->Data);
                    gApp->displayOff.store(state == 0, std::memory_order_relaxed);
                    UpdateOverlayVisibility(*gApp);
                }
            }
            return TRUE;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    HANDLE singleInstanceMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!singleInstanceMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    AppState app;
    app.hInst = hInstance;
    gApp = &app;

    LoadConfig(app.config);
    SyncConfigAtomics(app);

    WNDCLASSEXW overlayWc{};
    overlayWc.cbSize = sizeof(overlayWc);
    overlayWc.lpfnWndProc = OverlayWndProc;
    overlayWc.hInstance = hInstance;
    overlayWc.lpszClassName = kOverlayClassName;
    if (!RegisterClassExW(&overlayWc)) {
        CloseHandle(singleInstanceMutex);
        return 1;
    }

    WNDCLASSEXW trayWc{};
    trayWc.cbSize = sizeof(trayWc);
    trayWc.lpfnWndProc = TrayWndProc;
    trayWc.hInstance = hInstance;
    trayWc.lpszClassName = kTrayClassName;
    if (!RegisterClassExW(&trayWc)) {
        CloseHandle(singleInstanceMutex);
        return 1;
    }

    app.trayHwnd = CreateWindowExW(
        0, kTrayClassName, L"SnowfallOverlay", WS_OVERLAPPED,
        0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr
    );
    if (!app.trayHwnd) {
        CloseHandle(singleInstanceMutex);
        return 1;
    }

    if (!InitD3DResources(app)) {
        MessageBoxW(nullptr, GetUiStrings().d3dError, L"SnowfallOverlay", MB_ICONERROR);
        DestroyWindow(app.trayHwnd);
        CloseHandle(singleInstanceMutex);
        return 1;
    }

    app.trayIcon = CreateSnowflakeIcon();
    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.trayHwnd;
    app.nid.uID = 1;
    app.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    app.nid.uCallbackMessage = WM_TRAYICON;
    app.nid.hIcon = app.trayIcon;
    wcscpy_s(app.nid.szTip, GetUiStrings().tooltip);
    Shell_NotifyIconW(NIM_ADD, &app.nid);

    app.powerNotify = RegisterPowerSettingNotification(
        app.trayHwnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE
    );

    app.wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    RebuildMonitorOverlays(app);
    UpdateOverlayVisibility(app);

    app.hookForeground = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    app.hookMinimize = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    app.hookLocation = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );
    SetTimer(app.trayHwnd, TIMER_FS_POLL, 250, nullptr);

    app.renderThread = std::thread(RenderLoop, &app);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app.running.store(false, std::memory_order_release);
    if (app.wakeEvent) SetEvent(app.wakeEvent);
    if (app.renderThread.joinable()) app.renderThread.join();

    KillTimer(app.trayHwnd, TIMER_FS_POLL);
    KillTimer(app.trayHwnd, TIMER_FS_DEBOUNCE);
    if (app.hookForeground) UnhookWinEvent(app.hookForeground);
    if (app.hookMinimize) UnhookWinEvent(app.hookMinimize);
    if (app.hookLocation) UnhookWinEvent(app.hookLocation);
    if (app.powerNotify) UnregisterPowerSettingNotification(app.powerNotify);

    Shell_NotifyIconW(NIM_DELETE, &app.nid);
    if (app.trayIcon) DestroyIcon(app.trayIcon);

    DestroyMonitorOverlays(app);

    if (app.wakeEvent) CloseHandle(app.wakeEvent);
    gApp = nullptr;

    CoUninitialize();
    CloseHandle(singleInstanceMutex);
    return 0;
}

