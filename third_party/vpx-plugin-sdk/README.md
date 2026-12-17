# VPX plugin SDK (vendored)

Headers and the B2S event stream helper from the Visual Pinball X plugin SDK, copied unmodified so the
project builds on its own:

* `plugins/*.h`, `plugins/B2SPluginEventStream.cpp`: https://github.com/vpinball/vpinball/tree/master/plugins/plugins
  at commit `01908a0fb` (2026-12-12), GPL-3.0-or-later
* `plugins/pinmame/PinMAMEPlugin.h`, `plugins/pinmame/libpinmame.h`: https://github.com/vpinball/pinmame
  at commit `22e78fd5d1a800ca4e12eb5caccbc47fc257d6b3`, BSD-3-Clause

To build against another SDK version, pass `-DVPX_SDK_DIR=<folder containing plugins/>` to CMake.
