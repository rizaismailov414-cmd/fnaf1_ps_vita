FNaF1 PS3 platform source drop
================================

Files:
  src/ps3/ps3_main.c
  src/ps3/platform_ps3.c
  src/ps3/ps3_platform.h
  src/ps3/gpu_renderer_ps3.c
  src/ps3/game_audio_ps3.c
  src/ps3/asset_stream_ps3.c

Also updated:
  src/data_files.h      -> PS3 data root under /dev_hdd0/game/FNAF10001/USRDIR/
  Makefile              -> includes android_menu.c

IMPORTANT STATUS
----------------
This is a first platform implementation pass, NOT a verified working PS3 PKG.
The supplied repository does not include generated build headers such as:
  generated_game_rules.h, generated_scene_data.h, generated_subtitle_pack.h,
  generated_sprite_atlas.h, generated_native_font.h, generated_android_ui.h,
  generated_audio_bank.h, etc.
Those are produced by prepare_assets.py and are required before the full project
can compile.

The original Vita sources use Vita-only APIs. The Makefile must compile the PS3
replacement sources instead of src/asset_stream.c, src/gpu_renderer.c,
src/game_audio.c and src/menu_audio.c. The supplied Makefile already excludes
the latter three, and this drop adds asset_stream_ps3.c.

The RSX backend here uses a CPU raster path and a GCM-presented framebuffer.
It is intentionally a compatibility baseline, not a performance-optimized
hardware textured-quad renderer. The audio path is a preliminary libaudio /
Vorbis implementation. It needs a compile-and-fix pass against the exact
PSL1GHT + portlibs versions installed by the user.

Do not treat this archive as a finished game build. No ELF/SELF/PKG was produced
because PS3DEV/PSL1GHT is not installed in this environment.
