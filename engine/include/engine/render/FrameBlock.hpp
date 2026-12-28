#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace eng {

/// The per-frame uniform block every lit shader reads (content/shaders/include/frame.glsl, std140): member
/// for member, the same order and padding. MaterialLibrary fills it and uploads it once per view.
struct FrameBlock {
    static constexpr int kMaxPointLights = 16, kMaxBlobs = 32, kShadowTiles = 5;
    using Vec4 = std::array<float, 4>;
    using Mat4 = std::array<float, 16>; // column-major, as GLSL reads a mat4
    Mat4 viewProj{};
    std::array<Mat4, kShadowTiles> shadowMatrix{};
    float viewPos[3]{};       float time = 0;
    float viewForward[3]{};   float exposure = 1;
    float lightDir[3]{};      float fogDensity = 0;
    float lightColor[3]{};    int32_t hdrOutput = 0;
    float ambientSky[3]{};    int32_t viewMode = 0;
    float ambientGround[3]{}; int32_t shadowCount = 0;
    float fogColor[3]{};      int32_t pointLightCount = 0;
    float blobDir[3]{};       int32_t blobCount = 0;
    Vec4 blobParams{}, shadowSplits{}, shadowTexels{}, shadowParams{}, shadowFar{};
    std::array<Vec4, kShadowTiles> shadowAtlas{};
    std::array<Vec4, kMaxPointLights> pointLightPos{}, pointLightColor{}, pointLightSpot{}, pointLightFn{};
    std::array<Vec4, kMaxBlobs> blobCenter{}, blobSize{};
    Vec4 cloudShadowArea{}, cloudShadowParams{};
    Vec4 weather{}, shelterArea{}, rainDir{}, snow{}, snowStyle{}, snowSide{}, trample{}, trampleParams{}, interactionArea{}, interactionChannels{}, retro{};
};
// std140 offsets, as a GL driver reports them for frame.glsl
static_assert(offsetof(FrameBlock, shadowMatrix) == 64 && offsetof(FrameBlock, viewPos) == 384 && offsetof(FrameBlock, time) == 396);
static_assert(offsetof(FrameBlock, fogColor) == 480 && offsetof(FrameBlock, blobCount) == 508 && offsetof(FrameBlock, blobParams) == 512);
static_assert(offsetof(FrameBlock, shadowAtlas) == 592 && offsetof(FrameBlock, pointLightPos) == 672 && offsetof(FrameBlock, blobCenter) == 1696);
static_assert(offsetof(FrameBlock, cloudShadowArea) == 2720 && offsetof(FrameBlock, weather) == 2752 && offsetof(FrameBlock, rainDir) == 2784 && sizeof(FrameBlock) == 2928);

} // namespace eng
