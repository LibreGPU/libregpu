#!/bin/bash
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
glslangValidator -V "$SCRIPT_DIR/comp_vec.comp" -o /tmp/comp_vec.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/comp_shared.comp" -o /tmp/comp_shared.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tri.vert" -o /tmp/tri.vert.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tri.frag" -o /tmp/tri.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/mrt.frag" -o /tmp/mrt.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tex.vert" -o /tmp/tex.vert.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/tex.frag" -o /tmp/tex.frag.spv >/dev/null
glslangValidator -V "$SCRIPT_DIR/ubo_pc_tex.frag" -o /tmp/ubo_pc_tex.frag.spv >/dev/null
gcc -O2 "$SCRIPT_DIR/vk_gpu_suite.c" -lvulkan -lm -o /tmp/vk_gpu_suite
set +e
export PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
/tmp/vk_gpu_suite
