// Spatial upscaling of the finished scene: AMD's FidelityFX Super Resolution 1 (the header files in fsr/ are AMD's, MIT license), in two passes: EASU
// (edge adaptive upsampling) from the picture the scene was drawn in, to a picture of the window's size; and RCAS (a sharpening that undoes what the
// upsampling softened), into the swap chain image. Both work on the values as they are on the display (gamma encoded): the scene's image is read through
// a view that does not undo the sRGB curve, and what RCAS writes is made linear again, since the swap chain's format does the encoding.
//
// In the HDR mode the scene is a float picture of linear light (values above 1 kept), and the passes' pictures are float too: a pass whose input is linear (`linearInput`)
// applies the sRGB curve (extended above 1) to what it reads, so that FSR still works on perceptual values, and RCAS's output is made linear again by the same curve's
// inverse, as it is for the sRGB swap chain.

#define A_GPU 1
#define A_HLSL 1
#include "fsr/ffx_a.h"

[[vk::binding(0, 0)]] Texture2D<float4> inputImage;
[[vk::binding(1, 0)]] SamplerState inputSampler;

struct UpscaleParams
{
    float2 inputViewport; // the part of the input that holds the picture, in pixels
    float2 inputSize;     // the input image's size
    float2 outputSize;    // the picture it is made into
    float sharpness;      // RCAS: 0 is the sharpest, each whole number halves it
    float srgbOutput;     // 1 if the target is linear (the swap chain's sRGB format, or the HDR mode's float pictures): RCAS then writes linear values
    float linearInput;    // 1 if the input is linear light (the HDR mode's scene): the curve is applied to what is read
};
[[vk::push_constant]] ConstantBuffer<UpscaleParams> params;

// The sRGB curve, extended above 1 (what a highlight of the HDR mode's scene is, in the perceptual values FSR works on).
float4 linearToGamma(float4 c)
{
    c = max(c, 0.0);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { AF4 v = inputImage.GatherRed(inputSampler, p); return params.linearInput > 0.5 ? linearToGamma(v) : v; }
AF4 FsrEasuGF(AF2 p) { AF4 v = inputImage.GatherGreen(inputSampler, p); return params.linearInput > 0.5 ? linearToGamma(v) : v; }
AF4 FsrEasuBF(AF2 p) { AF4 v = inputImage.GatherBlue(inputSampler, p); return params.linearInput > 0.5 ? linearToGamma(v) : v; }

#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { AF4 v = inputImage.Load(int3(p, 0)); return params.linearInput > 0.5 ? linearToGamma(v) : v; }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}

#include "fsr/ffx_fsr1.h"

struct FullscreenOutput
{
    float4 pos : SV_Position;
};

// One triangle that covers the picture.
[shader("vertex")]
FullscreenOutput upscaleVertMain(uint vertexIndex : SV_VertexID)
{
    float2 corner = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    FullscreenOutput output;
    output.pos = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 easuFragMain(FullscreenOutput input) : SV_TARGET
{
    AU4 con0, con1, con2, con3;
    FsrEasuCon(con0, con1, con2, con3, params.inputViewport.x, params.inputViewport.y, params.inputSize.x, params.inputSize.y, params.outputSize.x,
               params.outputSize.y);
    AF3 color;
    FsrEasuF(color, AU2(input.pos.xy), con0, con1, con2, con3);
    return float4(color, 1.0);
}

float3 srgbToLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

[shader("fragment")]
float4 rcasFragMain(FullscreenOutput input) : SV_TARGET
{
    // (FsrRcasCon() written out: the packed half it makes for the 16-bit version needs capabilities the device does not enable, and this version does not use it.)
    AU4 con = AU4(asuint(exp2(-params.sharpness)), 0, 0, 0);
    AF1 r, g, b;
    FsrRcasF(r, g, b, AU2(input.pos.xy), con);
    float3 color = float3(r, g, b);
    return float4(params.srgbOutput > 0.5 ? srgbToLinear(color) : color, 1.0);
}
