// Spatial upscaling of the finished scene: AMD's FidelityFX Super Resolution 1 (the header files in fsr/ are AMD's, MIT license), in two passes: EASU
// (edge adaptive upsampling) from the picture the scene was drawn in, to a picture of the window's size; and RCAS (a sharpening that undoes what the
// upsampling softened), into the swap chain image. Both work on the values as they are on the display (gamma encoded): the scene's image is read through
// a view that does not undo the sRGB curve, and what RCAS writes is made linear again, since the swap chain's format does the encoding.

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
    float srgbOutput;     // 1 if the swap chain's format applies the sRGB curve (RCAS then writes linear values)
};
[[vk::push_constant]] ConstantBuffer<UpscaleParams> params;

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return inputImage.GatherRed(inputSampler, p); }
AF4 FsrEasuGF(AF2 p) { return inputImage.GatherGreen(inputSampler, p); }
AF4 FsrEasuBF(AF2 p) { return inputImage.GatherBlue(inputSampler, p); }

#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return inputImage.Load(int3(p, 0)); }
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
