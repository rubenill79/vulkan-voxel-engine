# AMD FidelityFX Super Resolution 1

`ffx_a.h` and `ffx_fsr1.h` are AMD's headers, unchanged, from
<https://github.com/GPUOpen-Effects/FidelityFX-FSR> (`ffx-fsr/`, v1.20210629). They are under the MIT license, which is in the files.
`../upscale.slang` includes them for the two passes (EASU, RCAS) of the spatial upscaler, `Core/Src/Upscaler.cpp`.
