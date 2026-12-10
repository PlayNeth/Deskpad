/* The X drivers' options, described in the user's language: the manuals (man 4 DRIVER, man 5 xorg.conf) are in
 * English only, and long, so the options of the drivers most used, and the ServerFlags, have short descriptions
 * here, to be translated. The others show the manual's own text. */
#include "cpl.h"
#include "xserver.h"

#include <string.h>
#include <strings.h>

typedef struct { const char *man, *name, *text; } OptDesc;

#define ZAPHOD N_("The RandR outputs this instance of the driver uses in Zaphod mode (one X screen per display), " \
                  "for example \"LVDS,VGA-0\". When it's used, every instance of the driver needs it.")
#define ASYNC_SECONDARIES N_("With several displays and DRI3 page flipping, only the main display (the one used for " \
                             "timing, usually the biggest) waits for its vertical blank; the others flip at once. " \
                             "They may tear a little, but animations don't slow down or judder when the displays " \
                             "don't refresh in step. Best when the displays mirror each other. Default: off.")
#define VRR N_("Variable refresh (FreeSync, Adaptive-Sync) on the screen's CRTCs when a program flips its frames " \
               "through the Present extension, as games do. Default: off.")
#define SWCURSOR N_("A cursor drawn by software instead of the hardware's. Default: off.")
#define ACCEL N_("Turns all hardware acceleration on or off. Default: on.")
#define SHADOW_PRIMARY N_("A \"shadow primary\" buffer for fast CPU access to the pixels, with separate scanout " \
                          "buffers for each display controller (CRTC). It may speed up some 2D work at the cost of " \
                          "3D and video, and it currently turns page flipping off. Default: off.")
#define TEARFREE_PROPERTY N_("The default of each output's TearFree property, which prevents tearing using the " \
                             "hardware's page flipping (two scanout buffers for each CRTC with it on). Set, every " \
                             "output starts on or off; unset (auto), it's on only for rotated or transformed outputs, " \
                             "RandR 1.4 secondary outputs and with VariableRefresh.")
#define SWAPBUFFERS_WAIT N_("glXSwapBuffers and glXCopySubBufferMESA wait until the display's scanline is outside " \
                            "the area being copied, to avoid tearing. Off, there's no waiting and tearing is likely. " \
                            "On, programs drawing at less than the refresh rate may lose frame rate.")

static const OptDesc descs[] = {
	/* modesetting (X.Org's and XLibre's) */
	{"modesetting", "SWcursor", SWCURSOR},
	{"modesetting", "kmsdev", N_("The DRM device to use. Default: /dev/dri/card0.")},
	{"modesetting", "ShadowFB", N_("Uses the shadow framebuffer layer. Default: on.")},
	{"modesetting", "DoubleShadow", N_("Keeps two copies of the shadow framebuffer and uploads only the tiles that "
	                                   "changed. Meant for server GPUs with a remote display (usually VNC), where "
	                                   "every write to the framebuffer is sent. Default: on for ASPEED and Matrox "
	                                   "G200, off otherwise.")},
	{"modesetting", "AccelMethod", N_("\"glamor\" (OpenGL acceleration) or \"none\". Default: glamor.")},
	{"modesetting", "PageFlip", N_("DRI3 page flipping: full-screen programs' frames shown without being copied. "
	                               "Default: on.")},
	{"modesetting", "VariableRefresh", VRR},
	{"modesetting", "AsyncFlipSecondaries", ASYNC_SECONDARIES},
	{"modesetting", "ZaphodHeads", ZAPHOD},
	{"modesetting", "UseGammaLUT", N_("Uses the GAMMA_LUT property where there is one, for gamma ramps with more "
	                                  "entries. Default: on for the kernel drivers known to handle it well.")},
	{"modesetting", "TearFree", N_("Prevents tearing using the hardware's page flipping: two extra scanout buffers "
	                               "for each CRTC, with damage tracking so only what changed is copied and nothing "
	                               "is flipped when the screen hasn't changed. Works on rotated and scaled outputs "
	                               "too. Full-screen programs still flip their own frames when PageFlip is on.")},
	{"modesetting", "Atomic", N_("Uses the kernel's atomic modesetting interface to set up the displays. "
	                             "Default: off.")},
	/* amdgpu */
	{"amdgpu", "SWcursor", SWCURSOR},
	{"amdgpu", "Accel", ACCEL},
	{"amdgpu", "ZaphodHeads", ZAPHOD},
	{"amdgpu", "DRI", N_("The highest DRI level to enable: 2 (DRI2) or 3 (DRI3). Default: 3 with X.Org 1.18.3 or "
	                     "newer, otherwise 2.")},
	{"amdgpu", "EnablePageFlip", N_("DRI2 page flipping. Default: on.")},
	{"amdgpu", "TearFree", TEARFREE_PROPERTY},
	{"amdgpu", "VariableRefresh", VRR},
	{"amdgpu", "AsyncFlipSecondaries", ASYNC_SECONDARIES},
	{"amdgpu", "AccelMethod", N_("\"none\" turns glamor off: all 2D drawing is done by the CPU, while 3D and video "
	                             "acceleration can still work. Mainly for bringing up OpenGL drivers. Default: "
	                             "glamor.")},
	{"amdgpu", "ShadowPrimary", SHADOW_PRIMARY},
	/* radeon */
	{"radeon", "SWcursor", SWCURSOR},
	{"radeon", "Accel", ACCEL},
	{"radeon", "ZaphodHeads", ZAPHOD},
	{"radeon", "ColorTiling", N_("The framebuffer addressed in tiled mode instead of linear, which can speed up 3D "
	                             "programs a lot; on R600 and newer, 1D tiling. Off when the kernel module is too "
	                             "old or the displays don't allow it. Default: on for most chips (R300 and newer), "
	                             "off for the oldest.")},
	{"radeon", "ColorTiling2D", N_("2D tiling, faster than 1D with 3D programs. R600 and newer only, with a recent "
	                               "enough Mesa (9.0 up to ARUBA, 9.2 for Southern Islands, 10.1 for Sea Islands). "
	                               "Default: on for R600 and newer.")},
	{"radeon", "DRI", N_("The highest DRI level to enable: 2 (DRI2) or 3 (DRI3). Default: 3 with X.Org 1.18.3 or "
	                     "newer and glamor, otherwise 2. DRI3 may not always work with EXA.")},
	{"radeon", "EnablePageFlip", N_("DRI2 page flipping, which every Radeon supports. Default: on.")},
	{"radeon", "TearFree", TEARFREE_PROPERTY},
	{"radeon", "AccelMethod", N_("The acceleration architecture: EXA (before TAHITI) or glamor (R300 and newer). "
	                             "Default: glamor for R600 and newer, EXA otherwise.")},
	{"radeon", "ShadowPrimary", SHADOW_PRIMARY},
	{"radeon", "EXAVSync", N_("Avoids tearing by stalling the engine until the display has passed the area being "
	                          "drawn: less tearing, less speed, and some chips become unstable. Default: off.")},
	{"radeon", "EXAPixmaps", N_("Lets EXA keep non-essential pixmaps in video memory, overriding the choice made "
	                            "from the amount of it. Default: on with more than 32 MB of video memory.")},
	{"radeon", "SwapbuffersWait", SWAPBUFFERS_WAIT},
	/* intel */
	{"intel", "ColorKey", N_("The pixel value of the video overlay's color key.")},
	{"intel", "VideoKey", N_("The same as ColorKey, under the name most other drivers use.")},
	{"intel", "DRI", N_("Turns DRI on or off. A driver name can be given instead, passed on to OpenGL, or the "
	                    "highest DRI level (\"1\", \"2\" or \"3\").")},
	{"intel", "CacheLines", N_("How much video memory 2D acceleration and video use with XAA. Less leaves more for "
	                           "3D textures; more can speed up 2D at 3D's cost.")},
	{"intel", "DDC", N_("Reads the displays' details over DDC.")},
	{"intel", "Dac6Bit", N_("6 bits per color component in 8-bit modes.")},
	{"intel", "XvMCSurfaces", N_("Turns XvMC on, with this many surfaces (6 or 7).")},
	{"intel", "Accel", N_("Turns acceleration on or off.")},
	{"intel", "Present", N_("Hardware counters and flow control for the Present extension.")},
	{"intel", "AccelMethod", N_("The acceleration backend: \"SNA\" (the newer) or \"UXA\" (the older); \"blt\" uses "
	                            "only the blitter, \"none\" turns acceleration off (for finding faults).")},
	{"intel", "TearFree", N_("Draws everything to a back buffer first and shows it in step with the display's "
	                         "refresh, so a frame is never shown half drawn. It takes a framebuffer's worth of "
	                         "memory, a little speed and a little output latency (not input latency). Compositors "
	                         "and full-screen games are sent straight to the screen, with no extra cost.")},
	{"intel", "ReprobeOutputs", N_("Looks for connected displays again when X starts, instead of trusting what the "
	                               "kernel found at boot. For displays the kernel misses.")},
	{"intel", "XvPreferOverlay", N_("The hardware overlay as the first Xv adaptor, for players that don't let you "
	                                "choose. It syncs to the vertical blank, but misbehaves with a compositor.")},
	{"intel", "Backlight", N_("The backlight control to use: one of the names under /sys/class/backlight, when the "
	                          "one found isn't the right one.")},
	{"intel", "CustomEDID", N_("EDIDs read from files instead of the displays, for each output: "
	                           "\"DP1:/path/dp1.edid,DP2:/path/dp2.edid\". For displays that report broken "
	                           "or incomplete EDIDs.")},
	{"intel", "FallbackDebug", N_("Writes to X's log each time acceleration falls back to the CPU.")},
	{"intel", "DebugFlushBatches", N_("Flushes the batch buffer after every operation (debugging).")},
	{"intel", "DebugFlushCaches", N_("Flushes the caches to memory at the end of every batch buffer (debugging).")},
	{"intel", "DebugWait", N_("Waits for every batch buffer to finish before going on: synchronous rendering "
	                          "(debugging).")},
	{"intel", "HWRotation", N_("Off, rotation is done in software (still on the GPU where it can) instead of the "
	                           "hardware's own, which is quicker and uses less power. For hardware rotation "
	                           "that misbehaves.")},
	{"intel", "VSync", N_("Rendering synchronized with the display's refresh, waiting until the display is outside "
	                      "the area to update. It slows all rendering and has caused many GPU hangs.")},
	{"intel", "PageFlip", N_("Page flipping on the vertical blank, so glXSwapBuffers shows a frame without copying "
	                         "it. Efficient, but it has caused many GPU hangs.")},
	{"intel", "SwapbuffersWait", SWAPBUFFERS_WAIT},
	{"intel", "TripleBuffer", N_("A third buffer for page flipping, so programs keep up with the refresh rate even "
	                             "when they sometimes miss a swap, instead of dropping to half. It adds a frame of "
	                             "latency.")},
	{"intel", "Tiling", N_("Pixmaps in tiled memory, usually much faster for complex drawing.")},
	{"intel", "LinearFramebuffer", N_("The framebuffer in linear memory. Tiled is needed for power saving, but "
	                                  "some setups need linear.")},
	{"intel", "RelaxedFencing", N_("Allocates only the memory the buffers need, a big gain in performance. Buggy on "
	                               "older chips (845 to 865, 915 to 945), where it's off by default.")},
	{"intel", "XvMC", N_("The XvMC driver: MPEG-2 motion compensation on the 915, 945 and G33. libIntelXvMC.so "
	                     "has to be named in the XvMCConfig file.")},
	{"intel", "Throttle", N_("Waits now and then for drawing to finish, so the GPU never falls far behind the CPU "
	                         "and delays stay unnoticeable, at some cost in throughput.")},
	{"intel", "HotPlug", N_("Tells programs when displays are connected or disconnected.")},
	{"intel", "Virtualheads", N_("Extra virtual outputs, sharing the framebuffer, for extending the desktop onto "
	                             "another GPU (Bumblebee). PRIME does this better.")},
	{"intel", "ZaphodHeads", ZAPHOD},
	/* nouveau */
	{"nouveau", "HWCursor", N_("The hardware cursor. Default: on.")},
	{"nouveau", "AccelMethod", N_("The acceleration method: \"none\" or \"exa\". Default: exa.")},
	{"nouveau", "NoAccel", N_("Turns acceleration off. Default: acceleration on.")},
	{"nouveau", "ShadowFB", N_("Uses the shadow framebuffer layer. Default: off.")},
	{"nouveau", "WrappedFB", N_("The wrapped framebuffer (wfb), NV50 and newer only; for old setups where drawing "
	                            "feels slow to show. Default: off.")},
	{"nouveau", "GLXVBlank", N_("OpenGL programs synchronized to the vertical blank: no tearing, but harmful when "
	                            "the GPU can't keep up with the refresh rate. Default: on.")},
	{"nouveau", "ZaphodHeads", ZAPHOD},
	{"nouveau", "PageFlip", N_("DRI2 page flipping. Default: on.")},
	{"nouveau", "SwapLimit", N_("How many OpenGL buffer swaps may be waiting before a program is held back: 1 is "
	                            "double buffering, 2 triple buffering. More can raise the frame rate, but adds lag "
	                            "in games. Nouveau handles up to 2 reliably. Default: 1.")},
	{"nouveau", "DRI", N_("The highest DRI level to enable: 2 or 3 (EXA follows it where it can). Default: 2.")},
	/* xorg.conf's ServerFlags */
	{"xorg.conf", "Debug", N_("Debugging switches, separated by commas. For now only dmabuf_capable, which lets "
	                          "glamor use some unstable buffer handling.")},
	{"xorg.conf", "DefaultServerLayout", N_("The ServerLayout section to use when X isn't given one with -layout.")},
	{"xorg.conf", "DontVTSwitch", N_("Ctrl+Alt+F1...F12 don't switch to the text consoles: the keys go to the "
	                                 "programs. Default: off.")},
	{"xorg.conf", "DontZap", N_("The key that ends X (Terminate_Server, usually Ctrl+Alt+Backspace) does "
	                            "nothing. Default: off.")},
	{"xorg.conf", "DontZoom", N_("Ctrl+Alt+Plus and Ctrl+Alt+Minus on the keypad don't switch video modes: the "
	                             "keys go to the programs. Default: off.")},
	{"xorg.conf", "DisableVidModeExtension", N_("Turns off the parts of the VidMode extension that change video "
	                                            "modes (used by xvidtune). Default: VidMode on.")},
	{"xorg.conf", "AllowNonLocalXvidtune", N_("Lets xvidtune and other VidMode programs connect from other "
	                                          "computers. Default: off.")},
	{"xorg.conf", "AllowMouseOpenFail", N_("The mouse and vmmouse drivers don't fail when the mouse can't be "
	                                       "opened. No effect on evdev or the others. Default: off.")},
	{"xorg.conf", "BlankTime", N_("Minutes idle before X's own screen saver blanks the screen (the same as X's -s; "
	                              "xset can change it while X runs). Default: 10.")},
	{"xorg.conf", "StandbyTime", N_("Minutes idle before DPMS puts the monitor on standby (xset can change it while "
	                                "X runs). Only for screens with the DPMS option. Default: 10.")},
	{"xorg.conf", "SuspendTime", N_("Minutes idle before DPMS suspends the monitor (xset can change it while X "
	                                "runs). Only for screens with the DPMS option. Default: 10.")},
	{"xorg.conf", "OffTime", N_("Minutes idle before DPMS turns the monitor off (xset can change it while X runs). "
	                            "Only for screens with the DPMS option. Default: 10.")},
	{"xorg.conf", "MaxClients", N_("The most programs that can connect to X at once: 64, 128, 256 or 512.")},
	{"xorg.conf", "NoPM", N_("Ignores power management events. Default: power management on where it's "
	                         "supported.")},
	{"xorg.conf", "Xinerama", N_("The Xinerama extension. Default: off.")},
	{"xorg.conf", "IndirectGLX", N_("Indirect GLX contexts (OpenGL drawn by X for the program). Default: off.")},
	{"xorg.conf", "DRI2", N_("DRI2. Default: off.")},
	{"xorg.conf", "GlxVisuals", N_("How many GLX visuals are offered: \"typical\" (the default), \"minimal\" (the "
	                               "fewest GLX allows) or \"all\".")},
	{"xorg.conf", "UseDefaultFontPath", N_("Includes the default font path even when xorg.conf names others. "
	                                       "Default: on.")},
	{"xorg.conf", "IgnoreABI", N_("Loads modules built for another, possibly incompatible, version of X. "
	                              "Default: off.")},
	{"xorg.conf", "AutoAddDevices", N_("Off, no input devices are added from udev. Default: on.")},
	{"xorg.conf", "AutoEnableDevices", N_("Off, input devices are added but not enabled: that's left to the "
	                                      "programs. Default: on.")},
	{"xorg.conf", "AutoAddGPU", N_("Off, no GPUs are added from udev (may be needed for Xinerama). Default: on.")},
	{"xorg.conf", "AutoBindGPU", N_("Secondary GPUs set up for display output and offloading by themselves, so a "
	                                "laptop's outputs wired to the second GPU work without xrandr "
	                                "--setprovideroutputsource. Default: on.")},
	{"xorg.conf", "Log", N_("Whether X's log is flushed (\"flush\") or synced to disk (\"sync\") after each "
	                        "message. Default: neither.")},
	{"xorg.conf", "AllowByteSwappedClients", N_("Lets programs with the other byte order connect. Default: on.")},
};

const char *xoption_desc(const char *man, const char *name, const char *manual)
{
	for (size_t i = 0; i < sizeof descs / sizeof *descs; i++)
		if (!strcmp(descs[i].man, man) && !strcasecmp(descs[i].name, name)) {
			return _(descs[i].text);
		}
	return manual;
}

const char *xoption_type(const char *type)
{
	static const char *const types[][2] = {{"boolean", N_("boolean")}, {"integer", N_("integer")},
	                                       {"string", N_("text")}, {"time", N_("minutes")}, {"layout", N_("layout")}};
	for (size_t i = 0; i < sizeof types / sizeof *types; i++)
		if (!strcasecmp(type, types[i][0]))
			return _(types[i][1]);
	return type;
}
