# SPDX-License-Identifier: MIT
#
# Meson integration snippet for Mesa src/imagination/vulkan/meson.build.
# Copy this directory to src/imagination/vulkan/winsys/libregpu/ and include
# it from src/imagination/vulkan/meson.build with subdir('winsys/libregpu').

libregpu_inc = include_directories(get_option('libregpu-include-dir'))

pvr_lgpu_files = files(
  'pvr_lgpu_winsys.c',
  'pvr_lgpu_winsys.h',
)

pvr_files += pvr_lgpu_files
pvr_includes += [libregpu_inc]
pvr_flags += ['-DPVR_SUPPORT_LIBREGPU_DRIVER']
