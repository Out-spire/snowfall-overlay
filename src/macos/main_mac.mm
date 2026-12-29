#import <Cocoa/Cocoa.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../common/snow_config.hpp"

namespace {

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

static NSString* const kMetalShaderSource = @R"MSL(#include <metal_stdlib>
using namespace metal;

struct FlakeData {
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

struct VSOut {
    float4 pos [[position]];
    float2 uv;
    float alpha;
    float style;
    float angle;
};

constant float2 kQuadPos[6] = {
    float2(-1.0, -1.0),
    float2( 1.0, -1.0),
    float2(-1.0,  1.0),
    float2(-1.0,  1.0),
    float2( 1.0, -1.0),
    float2( 1.0,  1.0)
};

vertex VSOut snow_vertex(
    uint vertId [[vertex_id]],
    uint instId [[instance_id]],
    device const FlakeData* flakes [[buffer(0)]],
    constant FrameConstants& cb [[buffer(1)]]
) {
    FlakeData f = flakes[instId];

    float size = f.sizePx * cb.dpiScale;
    float margin = size + 4.0;
    float totalH = cb.screenH + margin * 2.0;
    float totalW = cb.screenW + margin * 2.0;

    float yNorm = fract(f.startY + (cb.simTime * f.speedY * cb.speedMul * cb.dpiScale) / max(totalH, 1.0));
    float y = yNorm * totalH - margin;

    float depthFactor = saturate((f.sizePx - 2.0) / 13.0);
    float windPx = cb.windOffset * (0.45 + 0.85 * depthFactor) * cb.dpiScale;
    float flutterPx = sin(cb.simTime * f.swayFreq + f.phase) * f.swayAmp * cb.dpiScale;
    float xRaw = f.startX * totalW + windPx + flutterPx;
    float x = fmod(xRaw, totalW);
    if (x < 0.0) x += totalW;
    x -= margin;

    float2 corner = kQuadPos[vertId];
    float2 px = float2(x, y) + corner * (size * 0.5);

    float2 ndc;
    ndc.x = (px.x / max(cb.screenW, 1.0)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(cb.screenH, 1.0)) * 2.0;

    float edgeFade = smoothstep(-margin, size * 0.5, y) * smoothstep(cb.screenH + margin, cb.screenH - size * 0.5, y);

    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.uv = corner;
    o.alpha = f.alpha * cb.opacityMul * edgeFade;
    o.style = f.style;
    o.angle = f.phase + cb.simTime * f.spinSpeed;
    return o;
}

fragment float4 snow_fragment(VSOut i [[stage_in]]) {
    float r = length(i.uv);
    if (r > 1.0) discard_fragment();

    float softDisc = exp(-r * r * 3.8) * smoothstep(1.0, 0.25, r);

    float ca = cos(i.angle);
    float sa = sin(i.angle);
    float2 p = float2(i.uv.x * ca - i.uv.y * sa, i.uv.x * sa + i.uv.y * ca);
    float theta = atan2(p.y, p.x);
    float rays = pow(abs(cos(theta * 3.0)), 6.0);
    float star = saturate(exp(-r * r * 7.5) + rays * smoothstep(1.0, 0.12, r) * 0.65 * smoothstep(0.05, 0.25, r));

    float shape = mix(softDisc, max(softDisc * 0.72, star), i.style);
    float a = saturate(shape * i.alpha);

    float3 col = mix(float3(0.80, 0.91, 1.0), float3(1.0, 1.0, 1.0), smoothstep(0.20, 0.72, shape));
    return float4(col * a, a);
}

)MSL";

bool IsRussianLocale() {
    NSArray<NSString*>* langs = [NSLocale preferredLanguages];
    if (langs.count > 0 && [langs.firstObject hasPrefix:@"ru"]) {
        return true;
    }
    return false;
}

NSString* LStr(NSString* en, NSString* ru) {
    return IsRussianLocale() ? ru : en;
}

NSString* LaunchAgentPath() {
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/LaunchAgents/com.outspire.snowfall-overlay.plist"];
}

bool IsAutostartEnabled() {
    return [[NSFileManager defaultManager] fileExistsAtPath:LaunchAgentPath()];
}

void SetAutostartEnabled(bool enable) {
    NSString* path = LaunchAgentPath();
    NSFileManager* fm = [NSFileManager defaultManager];
    if (!enable) {
        [fm removeItemAtPath:path error:nil];
        return;
    }

    NSString* dir = [path stringByDeletingLastPathComponent];
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];

    NSString* execPath = [[NSBundle mainBundle] executablePath];
    if (!execPath) return;

    NSDictionary* plist = @{
        @"Label": @"com.outspire.snowfall-overlay",
        @"ProgramArguments": @[execPath],
        @"RunAtLoad": @YES,
        @"KeepAlive": @NO
    };
    [plist writeToFile:path atomically:YES];
}

NSImage* CreateSnowflakeMenuBarImage() {
    const CGFloat size = 18.0;
    NSImage* img = [NSImage imageWithSize:NSMakeSize(size, size) flipped:NO drawingHandler:^BOOL(NSRect dstRect) {
        [[NSColor blackColor] setStroke];
        NSPoint center = NSMakePoint(NSMidX(dstRect), NSMidY(dstRect));
        CGFloat radius = size * 0.42;

        NSBezierPath* path = [NSBezierPath bezierPath];
        path.lineWidth = 1.4;
        path.lineCapStyle = NSLineCapStyleRound;

        for (int i = 0; i < 6; ++i) {
            CGFloat angle = static_cast<CGFloat>(i) * (M_PI / 3.0);
            CGFloat ca = std::cos(angle);
            CGFloat sa = std::sin(angle);

            NSPoint tip = NSMakePoint(center.x + ca * radius, center.y + sa * radius);
            [path moveToPoint:center];
            [path lineToPoint:tip];

            CGFloat bx = center.x + ca * (radius * 0.56);
            CGFloat by = center.y + sa * (radius * 0.56);
            CGFloat bLen = radius * 0.30;
            for (int sign : {-1, 1}) {
                CGFloat ba = angle + sign * (M_PI / 3.5);
                [path moveToPoint:NSMakePoint(bx, by)];
                [path lineToPoint:NSMakePoint(bx + std::cos(ba) * bLen, by + std::sin(ba) * bLen)];
            }
        }
        [path stroke];
        return YES;
    }];
    [img setTemplate:YES];
    return img;
}

}

@interface SnowMetalView : NSView
@property (nonatomic, strong) CAMetalLayer* metalLayer;
@end

@implementation SnowMetalView
- (instancetype)initWithFrame:(NSRect)frameRect device:(id<MTLDevice>)device scale:(CGFloat)scale {
    self = [super initWithFrame:frameRect];
    if (self) {
        self.wantsLayer = YES;
        self.metalLayer = [CAMetalLayer layer];
        self.metalLayer.device = device;
        self.metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        self.metalLayer.framebufferOnly = YES;
        self.metalLayer.opaque = NO;
        self.metalLayer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
        self.metalLayer.contentsScale = scale;
        self.metalLayer.drawableSize = CGSizeMake(frameRect.size.width * scale, frameRect.size.height * scale);

        self.metalLayer.displaySyncEnabled = NO;
        self.layer = self.metalLayer;
    }
    return self;
}

- (CALayer*)makeBackingLayer {
    return self.metalLayer ?: [CAMetalLayer layer];
}
@end

struct ScreenOverlay {
    NSWindow* window = nil;
    SnowMetalView* view = nil;
    CGRect cgBounds{};
    int widthPx = 0;
    int heightPx = 0;
    float dpiScale = 1.0f;
    bool shown = false;
    bool fullscreenHidden = false;
    std::atomic<bool> shouldRender{false};
};

@interface SnowAppDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@end

@implementation SnowAppDelegate {
    id<MTLDevice> _device;
    id<MTLCommandQueue> _cmdQueue;
    id<MTLRenderPipelineState> _pipeline;
    id<MTLBuffer> _flakeBuffer;

    CVDisplayLinkRef _displayLink;
    bool _displayLinkRunning;

    NSStatusItem* _statusItem;
    NSMenu* _menu;
    NSTimer* _fsTimer;

    snow::Config _config;
    std::atomic<float> _speedMul;
    std::atomic<float> _opacityMul;
    std::atomic<int> _baseFlakes;
    std::atomic<bool> _windEnabled;
    std::atomic<bool> _anyVisible;
    std::atomic<bool> _anyFsHidden;
    std::atomic<bool> _allFsHidden;
    std::atomic<int> _currentFps;

    std::mutex _renderMutex;
    std::vector<ScreenOverlay*> _screens;

    double _lastTickSec;
    double _simTime;
    double _windOffset;
    double _fpsAccum;
    int _fpsFrames;
}

static CVReturn DisplayLinkCallback(
    CVDisplayLinkRef,
    const CVTimeStamp*,
    const CVTimeStamp*,
    CVOptionFlags,
    CVOptionFlags*,
    void* context
) {
    @autoreleasepool {
        SnowAppDelegate* delegate = (__bridge SnowAppDelegate*)context;
        [delegate renderFrame];
    }
    return kCVReturnSuccess;
}

- (void)loadConfig {
    NSUserDefaults* ud = [NSUserDefaults standardUserDefaults];
    _config.densityLevel = std::clamp<int>(static_cast<int>([ud objectForKey:@"density"] ? [ud integerForKey:@"density"] : 1), 0, 2);
    _config.speedLevel = std::clamp<int>(static_cast<int>([ud objectForKey:@"speed"] ? [ud integerForKey:@"speed"] : 0), 0, 2);
    _config.opacityLevel = std::clamp<int>(static_cast<int>([ud objectForKey:@"opacity"] ? [ud integerForKey:@"opacity"] : 0), 0, 2);
    _config.windEnabled = [ud objectForKey:@"wind"] ? [ud boolForKey:@"wind"] : true;
    _config.paused = false;
    [self syncAtomics];
}

- (void)saveConfig {
    NSUserDefaults* ud = [NSUserDefaults standardUserDefaults];
    [ud setInteger:_config.densityLevel forKey:@"density"];
    [ud setInteger:_config.speedLevel forKey:@"speed"];
    [ud setInteger:_config.opacityLevel forKey:@"opacity"];
    [ud setBool:_config.windEnabled forKey:@"wind"];
}

- (void)syncAtomics {
    _speedMul.store(_config.SpeedMultiplier(), std::memory_order_relaxed);
    _opacityMul.store(_config.OpacityMultiplier(), std::memory_order_relaxed);
    _baseFlakes.store(_config.BaseFlakeCount(), std::memory_order_relaxed);
    _windEnabled.store(_config.windEnabled, std::memory_order_relaxed);
}

- (BOOL)initMetal {
    _device = MTLCreateSystemDefaultDevice();
    if (!_device) return NO;
    _cmdQueue = [_device newCommandQueue];
    if (!_cmdQueue) return NO;

    NSError* err = nil;
    id<MTLLibrary> lib = [_device newLibraryWithSource:kMetalShaderSource options:nil error:&err];
    if (!lib) {
        NSLog(@"Metal shader compile error: %@", err);
        return NO;
    }

    MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction = [lib newFunctionWithName:@"snow_vertex"];
    desc.fragmentFunction = [lib newFunctionWithName:@"snow_fragment"];
    desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    desc.colorAttachments[0].blendingEnabled = YES;
    desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
    desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
    desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
    desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;

    _pipeline = [_device newRenderPipelineStateWithDescriptor:desc error:&err];
    if (!_pipeline) {
        NSLog(@"Metal pipeline error: %@", err);
        return NO;
    }

    auto flakes = snow::GenerateFlakes(snow::kMaxFlakesPerMonitor);
    _flakeBuffer = [_device newBufferWithBytes:flakes.data()
                                        length:flakes.size() * sizeof(snow::FlakeData)
                                       options:MTLResourceStorageModeShared];
    return _flakeBuffer != nil;
}

- (void)destroyScreens {
    std::lock_guard<std::mutex> lock(_renderMutex);
    for (ScreenOverlay* s : _screens) {
        s->shouldRender.store(false, std::memory_order_relaxed);
        [s->window orderOut:nil];
        [s->window close];
        delete s;
    }
    _screens.clear();
}

- (void)rebuildScreens {
    [self destroyScreens];

    NSArray<NSScreen*>* allScreens = [NSScreen screens];
    if (allScreens.count == 0) return;

    CGFloat mainHeight = allScreens.firstObject.frame.size.height;

    std::lock_guard<std::mutex> lock(_renderMutex);
    for (NSScreen* screen in allScreens) {
        NSRect frame = screen.frame;
        CGFloat scale = screen.backingScaleFactor > 0.0 ? screen.backingScaleFactor : 1.0;

        NSWindow* win = [[NSWindow alloc] initWithContentRect:frame
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.opaque = NO;
        win.backgroundColor = [NSColor clearColor];
        win.hasShadow = NO;
        win.ignoresMouseEvents = YES;
        win.releasedWhenClosed = NO;
        win.level = NSFloatingWindowLevel;

        win.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                 NSWindowCollectionBehaviorStationary |
                                 NSWindowCollectionBehaviorIgnoresCycle;

        SnowMetalView* view = [[SnowMetalView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)
                                                            device:_device
                                                             scale:scale];
        win.contentView = view;

        auto* ov = new ScreenOverlay();
        ov->window = win;
        ov->view = view;
        ov->cgBounds = CGRectMake(
            frame.origin.x,
            mainHeight - (frame.origin.y + frame.size.height),
            frame.size.width,
            frame.size.height
        );
        ov->widthPx = static_cast<int>(std::lround(frame.size.width * scale));
        ov->heightPx = static_cast<int>(std::lround(frame.size.height * scale));
        ov->dpiScale = static_cast<float>(scale);
        _screens.push_back(ov);
    }

    if (_displayLink) {
        CGDirectDisplayID bestDisplay = CGMainDisplayID();
        double bestHz = 0.0;
        for (NSScreen* screen in allScreens) {
            NSNumber* num = screen.deviceDescription[@"NSScreenNumber"];
            if (!num) continue;
            CGDirectDisplayID did = static_cast<CGDirectDisplayID>(num.unsignedIntValue);
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(did);
            if (mode) {
                double hz = CGDisplayModeGetRefreshRate(mode);
                CGDisplayModeRelease(mode);
                if (hz > bestHz) {
                    bestHz = hz;
                    bestDisplay = did;
                }
            }
        }
        CVDisplayLinkSetCurrentCGDisplay(_displayLink, bestDisplay);
    }
}

- (void)updateDisplayLinkState:(bool)wantRunning {
    if (!_displayLink) return;
    if (wantRunning && !_displayLinkRunning) {
        _lastTickSec = CACurrentMediaTime();
        _fpsAccum = 0.0;
        _fpsFrames = 0;
        CVDisplayLinkStart(_displayLink);
        _displayLinkRunning = true;
    } else if (!wantRunning && _displayLinkRunning) {
        CVDisplayLinkStop(_displayLink);
        _displayLinkRunning = false;
        _currentFps.store(0, std::memory_order_relaxed);
    }
}

- (void)updateVisibility {
    pid_t selfPid = getpid();
    std::vector<bool> fsHidden(_screens.size(), false);

    if (!_config.paused && !_screens.empty()) {
        CFArrayRef winList = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID
        );
        if (winList) {
            NSArray* windows = (__bridge NSArray*)winList;
            NSSet* ignoredOwners = [NSSet setWithObjects:
                @"Dock", @"Window Server", @"Wallpaper", @"Control Center",
                @"Notification Center", @"Spotlight", @"SystemUIServer", nil];

            for (NSDictionary* info in windows) {
                NSNumber* pidNum = info[(__bridge NSString*)kCGWindowOwnerPID];
                if (pidNum && pidNum.intValue == selfPid) continue;

                NSString* owner = info[(__bridge NSString*)kCGWindowOwnerName];
                if (owner && [ignoredOwners containsObject:owner]) continue;

                NSNumber* layerNum = info[(__bridge NSString*)kCGWindowLayer];
                int layer = layerNum ? layerNum.intValue : 0;
                if (layer < 0 || layer >= 25) continue;

                NSNumber* alphaNum = info[(__bridge NSString*)kCGWindowAlpha];
                if (alphaNum && alphaNum.doubleValue < 0.05) continue;

                NSDictionary* boundsDict = info[(__bridge NSString*)kCGWindowBounds];
                CGRect wb = CGRectZero;
                if (!boundsDict || !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsDict, &wb)) {
                    continue;
                }
                if (wb.size.width < 120 || wb.size.height < 120) continue;

                for (size_t i = 0; i < _screens.size(); ++i) {
                    if (fsHidden[i]) continue;
                    const CGRect& sb = _screens[i]->cgBounds;
                    constexpr CGFloat tol = 2.0;
                    bool coversFull =
                        CGRectGetMinX(wb) <= CGRectGetMinX(sb) + tol &&
                        CGRectGetMinY(wb) <= CGRectGetMinY(sb) + tol &&
                        CGRectGetMaxX(wb) >= CGRectGetMaxX(sb) - tol &&
                        CGRectGetMaxY(wb) >= CGRectGetMaxY(sb) - tol;
                    if (coversFull) {
                        fsHidden[i] = true;
                    }
                }
            }
            CFRelease(winList);
        }
    }

    bool anyVisible = false;
    bool anyFs = false;
    bool allFs = !_screens.empty();

    for (size_t i = 0; i < _screens.size(); ++i) {
        ScreenOverlay* s = _screens[i];
        s->fullscreenHidden = fsHidden[i];
        if (fsHidden[i]) anyFs = true;
        else allFs = false;

        bool wantShow = !_config.paused && !fsHidden[i];
        s->shouldRender.store(wantShow, std::memory_order_relaxed);
        if (wantShow) anyVisible = true;

        if (wantShow && !s->shown) {
            [s->window orderFrontRegardless];
            s->shown = true;
        } else if (!wantShow && s->shown) {
            [s->window orderOut:nil];
            s->shown = false;
        }
    }

    _anyVisible.store(anyVisible, std::memory_order_relaxed);
    _anyFsHidden.store(anyFs, std::memory_order_relaxed);
    _allFsHidden.store(allFs, std::memory_order_relaxed);
    [self updateDisplayLinkState:anyVisible];
}

- (void)renderFrame {
    if (!_anyVisible.load(std::memory_order_relaxed)) return;

    double now = CACurrentMediaTime();
    double dt = now - _lastTickSec;
    _lastTickSec = now;
    if (dt <= 0.0) return;

    dt = std::clamp(dt, 0.0, 0.1);

    _simTime += dt;
    if (_windEnabled.load(std::memory_order_relaxed)) {
        _windOffset += snow::ComputeWindVelocity(_simTime) * dt;
    }

    float speedMul = _speedMul.load(std::memory_order_relaxed);
    float opacityMul = _opacityMul.load(std::memory_order_relaxed);
    int baseFlakes = _baseFlakes.load(std::memory_order_relaxed);

    bool drewAny = false;
    {
        std::lock_guard<std::mutex> lock(_renderMutex);
        for (ScreenOverlay* s : _screens) {
            if (!s || !s->shouldRender.load(std::memory_order_relaxed)) continue;
            id<CAMetalDrawable> drawable = [s->view.metalLayer nextDrawable];
            if (!drawable) continue;

            MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
            rpd.colorAttachments[0].texture = drawable.texture;
            rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
            rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
            rpd.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);

            id<MTLCommandBuffer> cmdBuf = [_cmdQueue commandBuffer];
            id<MTLRenderCommandEncoder> enc = [cmdBuf renderCommandEncoderWithDescriptor:rpd];

            FrameConstants cb{};
            cb.screenW = static_cast<float>(s->widthPx);
            cb.screenH = static_cast<float>(s->heightPx);
            cb.simTime = static_cast<float>(_simTime);
            cb.windOffset = static_cast<float>(_windOffset);
            cb.speedMul = speedMul;
            cb.opacityMul = opacityMul;
            cb.dpiScale = s->dpiScale;

            int count = snow::FlakeCountForScreen(baseFlakes, s->widthPx, s->heightPx);

            [enc setRenderPipelineState:_pipeline];
            [enc setVertexBuffer:_flakeBuffer offset:0 atIndex:0];
            [enc setVertexBytes:&cb length:sizeof(cb) atIndex:1];
            [enc drawPrimitives:MTLPrimitiveTypeTriangle
                    vertexStart:0
                    vertexCount:6
                  instanceCount:static_cast<NSUInteger>(count)];
            [enc endEncoding];

            [cmdBuf presentDrawable:drawable];
            [cmdBuf commit];
            drewAny = true;
        }
    }

    if (drewAny) {
        _fpsFrames++;
        _fpsAccum += dt;
        if (_fpsAccum >= 0.5) {
            _currentFps.store(static_cast<int>(std::lround(_fpsFrames / _fpsAccum)), std::memory_order_relaxed);
            _fpsFrames = 0;
            _fpsAccum = 0.0;
        }
    }
}

- (void)setupStatusBar {
    _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    _statusItem.button.image = CreateSnowflakeMenuBarImage();
    _statusItem.button.toolTip = @"Snowfall Overlay";

    _menu = [[NSMenu alloc] init];
    _menu.delegate = self;
    _statusItem.menu = _menu;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    [menu removeAllItems];

    NSString* statusStr = nil;
    if (_config.paused) {
        statusStr = LStr(@"Status: paused", @"Статус: на паузе");
    } else if (_allFsHidden.load(std::memory_order_relaxed)) {
        statusStr = LStr(@"Status: hidden (fullscreen app)", @"Статус: скрыт (полноэкранный режим)");
    } else {
        int fps = _currentFps.load(std::memory_order_relaxed);
        NSString* base = LStr(@"Status: active", @"Статус: активно");
        if (fps > 0) statusStr = [NSString stringWithFormat:@"%@ (%d FPS)", base, fps];
        else statusStr = base;
    }

    NSMenuItem* statusItem = [[NSMenuItem alloc] initWithTitle:statusStr action:nil keyEquivalent:@""];
    statusItem.enabled = NO;
    [menu addItem:statusItem];
    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem* pauseItem = [[NSMenuItem alloc]
        initWithTitle:_config.paused ? LStr(@"Resume Snow", @"Возобновить снег") : LStr(@"Pause", @"Пауза")
               action:@selector(onTogglePause:)
        keyEquivalent:@""];
    pauseItem.target = self;
    [menu addItem:pauseItem];

    NSMenuItem* intensityParent = [[NSMenuItem alloc] initWithTitle:LStr(@"Intensity", @"Интенсивность") action:nil keyEquivalent:@""];
    NSMenu* intensityMenu = [[NSMenu alloc] init];
    NSArray<NSString*>* densityNames = @[
        LStr(@"Light", @"Лёгкий"),
        LStr(@"Medium", @"Средний"),
        LStr(@"Heavy", @"Снегопад")
    ];
    for (int i = 0; i < 3; ++i) {
        NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:densityNames[i] action:@selector(onSetDensity:) keyEquivalent:@""];
        it.target = self;
        it.tag = i;
        it.state = (_config.densityLevel == i) ? NSControlStateValueOn : NSControlStateValueOff;
        [intensityMenu addItem:it];
    }
    intensityParent.submenu = intensityMenu;
    [menu addItem:intensityParent];

    NSMenuItem* speedParent = [[NSMenuItem alloc] initWithTitle:LStr(@"Speed", @"Скорость") action:nil keyEquivalent:@""];
    NSMenu* speedMenu = [[NSMenu alloc] init];
    NSArray<NSString*>* speedNames = @[
        LStr(@"Slow", @"Медленно"),
        LStr(@"Normal", @"Обычно"),
        LStr(@"Fast", @"Быстро")
    ];
    for (int i = 0; i < 3; ++i) {
        NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:speedNames[i] action:@selector(onSetSpeed:) keyEquivalent:@""];
        it.target = self;
        it.tag = i;
        it.state = (_config.speedLevel == i) ? NSControlStateValueOn : NSControlStateValueOff;
        [speedMenu addItem:it];
    }
    speedParent.submenu = speedMenu;
    [menu addItem:speedParent];

    NSMenuItem* opacityParent = [[NSMenuItem alloc] initWithTitle:LStr(@"Brightness", @"Яркость снега") action:nil keyEquivalent:@""];
    NSMenu* opacityMenu = [[NSMenu alloc] init];
    NSArray<NSString*>* opacityNames = @[
        LStr(@"Subtle (55%)", @"Ненавязчивый (55%)"),
        LStr(@"Normal (80%)", @"Обычный (80%)"),
        LStr(@"Bright (100%)", @"Яркий (100%)")
    ];
    for (int i = 0; i < 3; ++i) {
        NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:opacityNames[i] action:@selector(onSetOpacity:) keyEquivalent:@""];
        it.target = self;
        it.tag = i;
        it.state = (_config.opacityLevel == i) ? NSControlStateValueOn : NSControlStateValueOff;
        [opacityMenu addItem:it];
    }
    opacityParent.submenu = opacityMenu;
    [menu addItem:opacityParent];

    NSMenuItem* windItem = [[NSMenuItem alloc] initWithTitle:LStr(@"Wind", @"Ветер") action:@selector(onToggleWind:) keyEquivalent:@""];
    windItem.target = self;
    windItem.state = _config.windEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:windItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem* autoItem = [[NSMenuItem alloc] initWithTitle:LStr(@"Start at Login", @"Автозапуск при входе") action:@selector(onToggleAutostart:) keyEquivalent:@""];
    autoItem.target = self;
    autoItem.state = IsAutostartEnabled() ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:autoItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:LStr(@"Quit", @"Выход") action:@selector(onQuit:) keyEquivalent:@"q"];
    quitItem.target = self;
    [menu addItem:quitItem];
}

- (void)onTogglePause:(id)sender {
    (void)sender;
    _config.paused = !_config.paused;
    [self updateVisibility];
}

- (void)onSetDensity:(NSMenuItem*)sender {
    _config.densityLevel = static_cast<int>(sender.tag);
    [self syncAtomics];
    [self saveConfig];
}

- (void)onSetSpeed:(NSMenuItem*)sender {
    _config.speedLevel = static_cast<int>(sender.tag);
    [self syncAtomics];
    [self saveConfig];
}

- (void)onSetOpacity:(NSMenuItem*)sender {
    _config.opacityLevel = static_cast<int>(sender.tag);
    [self syncAtomics];
    [self saveConfig];
}

- (void)onToggleWind:(id)sender {
    (void)sender;
    _config.windEnabled = !_config.windEnabled;
    [self syncAtomics];
    [self saveConfig];
}

- (void)onToggleAutostart:(id)sender {
    (void)sender;
    SetAutostartEnabled(!IsAutostartEnabled());
}

- (void)onQuit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

- (void)onScreensChanged:(NSNotification*)note {
    (void)note;
    [self rebuildScreens];
    [self updateVisibility];
}

- (void)onWorkspaceChanged:(NSNotification*)note {
    (void)note;
    [self updateVisibility];
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    _lastTickSec = CACurrentMediaTime();
    _simTime = 0.0;
    _windOffset = 0.0;
    _fpsAccum = 0.0;
    _fpsFrames = 0;
    _displayLink = nullptr;
    _displayLinkRunning = false;

    [self loadConfig];
    if (![self initMetal]) {
        NSAlert* alert = [[NSAlert alloc] init];
        alert.messageText = @"Snowfall Overlay";
        alert.informativeText = LStr(@"Metal GPU initialization failed.", @"Не удалось инициализировать Metal GPU.");
        [alert runModal];
        [NSApp terminate:nil];
        return;
    }

    [self setupStatusBar];

    CVDisplayLinkCreateWithActiveCGDisplays(&_displayLink);
    if (_displayLink) {
        CVDisplayLinkSetOutputCallback(_displayLink, DisplayLinkCallback, (__bridge void*)self);
    }

    [self rebuildScreens];

    NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self selector:@selector(onScreensChanged:) name:NSApplicationDidChangeScreenParametersNotification object:nil];

    NSNotificationCenter* wsNc = [[NSWorkspace sharedWorkspace] notificationCenter];
    [wsNc addObserver:self selector:@selector(onWorkspaceChanged:) name:NSWorkspaceDidActivateApplicationNotification object:nil];
    [wsNc addObserver:self selector:@selector(onWorkspaceChanged:) name:NSWorkspaceActiveSpaceDidChangeNotification object:nil];
    [wsNc addObserver:self selector:@selector(onWorkspaceChanged:) name:NSWorkspaceScreensDidSleepNotification object:nil];
    [wsNc addObserver:self selector:@selector(onWorkspaceChanged:) name:NSWorkspaceScreensDidWakeNotification object:nil];

    _fsTimer = [NSTimer scheduledTimerWithTimeInterval:0.25
                                                target:self
                                              selector:@selector(updateVisibility)
                                              userInfo:nil
                                               repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:_fsTimer forMode:NSRunLoopCommonModes];

    [self updateVisibility];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    [_fsTimer invalidate];
    _fsTimer = nil;
    [self updateDisplayLinkState:false];
    if (_displayLink) {
        CVDisplayLinkRelease(_displayLink);
        _displayLink = nullptr;
    }
    [self destroyScreens];
}

@end

int main(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        SnowAppDelegate* delegate = [[SnowAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}

