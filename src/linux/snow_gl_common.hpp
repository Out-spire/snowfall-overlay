#pragma once

#include <cstdio>
#include <vector>

#include "../common/snow_config.hpp"

namespace snow_gl {

inline const char* VertexShaderSource(bool es3) {
    if (es3) {
        return R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aAttr0;
layout(location = 1) in vec4 aAttr1;
layout(location = 2) in vec4 aAttr2;

uniform vec4 uScreenAndTime;
uniform vec4 uParams;

out vec2 vUv;
out float vAlpha;
out float vStyle;
out float vAngle;

const vec2 kQuadPos[6] = vec2[6](
    vec2(-1.0, -1.0),
    vec2( 1.0, -1.0),
    vec2(-1.0,  1.0),
    vec2(-1.0,  1.0),
    vec2( 1.0, -1.0),
    vec2( 1.0,  1.0)
);

void main() {
    float screenW    = uScreenAndTime.x;
    float screenH    = uScreenAndTime.y;
    float simTime    = uScreenAndTime.z;
    float windOffset = uScreenAndTime.w;
    float speedMul   = uParams.x;
    float opacityMul = uParams.y;
    float dpiScale   = uParams.z;

    float size = aAttr0.w * dpiScale;
    float margin = size + 4.0;
    float totalH = screenH + margin * 2.0;
    float totalW = screenW + margin * 2.0;

    float yNorm = fract(aAttr0.y + (simTime * aAttr0.z * speedMul * dpiScale) / max(totalH, 1.0));
    float y = yNorm * totalH - margin;

    float depthFactor = clamp((aAttr0.w - 2.0) / 13.0, 0.0, 1.0);
    float windPx = windOffset * (0.45 + 0.85 * depthFactor) * dpiScale;
    float flutterPx = sin(simTime * aAttr1.y + aAttr1.z) * aAttr1.x * dpiScale;
    float xRaw = aAttr0.x * totalW + windPx + flutterPx;
    float x = mod(xRaw, totalW) - margin;

    vec2 corner = kQuadPos[gl_VertexID];
    vec2 px = vec2(x, y) + corner * (size * 0.5);

    vec2 ndc;
    ndc.x = (px.x / max(screenW, 1.0)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(screenH, 1.0)) * 2.0;

    float edgeFade = smoothstep(-margin, size * 0.5, y) * smoothstep(screenH + margin, screenH - size * 0.5, y);

    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = corner;
    vAlpha = aAttr1.w * opacityMul * edgeFade;
    vStyle = aAttr2.y;
    vAngle = aAttr1.z + simTime * aAttr2.x;
}

)GLSL";
    }

    return R"GLSL(#version 330 core

layout(location = 0) in vec4 aAttr0;
layout(location = 1) in vec4 aAttr1;
layout(location = 2) in vec4 aAttr2;

uniform vec4 uScreenAndTime;
uniform vec4 uParams;

out vec2 vUv;
out float vAlpha;
out float vStyle;
out float vAngle;

const vec2 kQuadPos[6] = vec2[6](
    vec2(-1.0, -1.0),
    vec2( 1.0, -1.0),
    vec2(-1.0,  1.0),
    vec2(-1.0,  1.0),
    vec2( 1.0, -1.0),
    vec2( 1.0,  1.0)
);

void main() {
    float screenW    = uScreenAndTime.x;
    float screenH    = uScreenAndTime.y;
    float simTime    = uScreenAndTime.z;
    float windOffset = uScreenAndTime.w;
    float speedMul   = uParams.x;
    float opacityMul = uParams.y;
    float dpiScale   = uParams.z;

    float size = aAttr0.w * dpiScale;
    float margin = size + 4.0;
    float totalH = screenH + margin * 2.0;
    float totalW = screenW + margin * 2.0;

    float yNorm = fract(aAttr0.y + (simTime * aAttr0.z * speedMul * dpiScale) / max(totalH, 1.0));
    float y = yNorm * totalH - margin;

    float depthFactor = clamp((aAttr0.w - 2.0) / 13.0, 0.0, 1.0);
    float windPx = windOffset * (0.45 + 0.85 * depthFactor) * dpiScale;
    float flutterPx = sin(simTime * aAttr1.y + aAttr1.z) * aAttr1.x * dpiScale;
    float xRaw = aAttr0.x * totalW + windPx + flutterPx;
    float x = mod(xRaw, totalW) - margin;

    vec2 corner = kQuadPos[gl_VertexID];
    vec2 px = vec2(x, y) + corner * (size * 0.5);

    vec2 ndc;
    ndc.x = (px.x / max(screenW, 1.0)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(screenH, 1.0)) * 2.0;

    float edgeFade = smoothstep(-margin, size * 0.5, y) * smoothstep(screenH + margin, screenH - size * 0.5, y);

    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = corner;
    vAlpha = aAttr1.w * opacityMul * edgeFade;
    vStyle = aAttr2.y;
    vAngle = aAttr1.z + simTime * aAttr2.x;
}

)GLSL";
}

inline const char* FragmentShaderSource(bool es3) {
    if (es3) {
        return R"GLSL(#version 300 es
precision highp float;

in vec2 vUv;
in float vAlpha;
in float vStyle;
in float vAngle;

out vec4 outColor;

void main() {
    float r = length(vUv);
    if (r > 1.0) discard;

    float softDisc = exp(-r * r * 3.8) * smoothstep(1.0, 0.25, r);

    float ca = cos(vAngle);
    float sa = sin(vAngle);
    vec2 p = vec2(vUv.x * ca - vUv.y * sa, vUv.x * sa + vUv.y * ca);
    float theta = atan(p.y, p.x);
    float rays = pow(abs(cos(theta * 3.0)), 6.0);
    float star = clamp(exp(-r * r * 7.5) + rays * smoothstep(1.0, 0.12, r) * 0.65 * smoothstep(0.05, 0.25, r), 0.0, 1.0);

    float shape = mix(softDisc, max(softDisc * 0.72, star), vStyle);
    float a = clamp(shape * vAlpha, 0.0, 1.0);

    vec3 col = mix(vec3(0.80, 0.91, 1.0), vec3(1.0, 1.0, 1.0), smoothstep(0.20, 0.72, shape));
    outColor = vec4(col * a, a);
}

)GLSL";
    }

    return R"GLSL(#version 330 core

in vec2 vUv;
in float vAlpha;
in float vStyle;
in float vAngle;

out vec4 outColor;

void main() {
    float r = length(vUv);
    if (r > 1.0) discard;

    float softDisc = exp(-r * r * 3.8) * smoothstep(1.0, 0.25, r);

    float ca = cos(vAngle);
    float sa = sin(vAngle);
    vec2 p = vec2(vUv.x * ca - vUv.y * sa, vUv.x * sa + vUv.y * ca);
    float theta = atan(p.y, p.x);
    float rays = pow(abs(cos(theta * 3.0)), 6.0);
    float star = clamp(exp(-r * r * 7.5) + rays * smoothstep(1.0, 0.12, r) * 0.65 * smoothstep(0.05, 0.25, r), 0.0, 1.0);

    float shape = mix(softDisc, max(softDisc * 0.72, star), vStyle);
    float a = clamp(shape * vAlpha, 0.0, 1.0);

    vec3 col = mix(vec3(0.80, 0.91, 1.0), vec3(1.0, 1.0, 1.0), smoothstep(0.20, 0.72, shape));
    outColor = vec4(col * a, a);
}

)GLSL";
}

}

