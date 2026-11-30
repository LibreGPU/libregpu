#!/bin/bash
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
glslangValidator -V "$SCRIPT_DIR/comp_vec.comp" -o /tmp/comp_vec.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tri.vert" -o /tmp/tri.vert.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tri.frag" -o /tmp/tri.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tex.vert" -o /tmp/tex.vert.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tex.frag" -o /tmp/tex.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_srgb.frag" -o /tmp/comp_srgb.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_yuv_nv12.frag" -o /tmp/comp_yuv_nv12.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_subpixel_dual.frag" -o /tmp/comp_subpixel_dual.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_subpixel_fallback.frag" -o /tmp/comp_subpixel_fallback.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_3dlut.frag" -o /tmp/comp_3dlut.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_kawase.frag" -o /tmp/comp_kawase.frag.spv >/dev/null
gcc -O2 -Wall -Wextra "$SCRIPT_DIR/vk_desktop_comp_suite.c" -lvulkan -lm -o /tmp/vk_desktop_comp_suite
set +e
export PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
/tmp/vk_desktop_comp_suite
