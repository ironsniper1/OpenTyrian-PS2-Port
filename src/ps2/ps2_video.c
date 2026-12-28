/*
 * OpenTyrian: A modern cross-platform port of Tyrian
 * Copyright (C) The OpenTyrian Development Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

/*
 * PlayStation 2 video output.  Replaces video.c and video_scale*.c.
 *
 * The game draws 320x200 8-bit frames.  The Graphics Synthesizer can sample
 * paletted textures, so a frame is sent as it is (64000 bytes of indices and a
 * 1 KiB CLUT) and the GS does the palette lookup and the scaling.  Everything
 * for a frame is in one DMA chain; the EE only writes back its data cache.
 *
 * There are three frame buffers.  A finished one is queued and the vertical
 * blank interrupt shows it, so the game never sleeps waiting for a flip.
 */
#include "video.h"

#include "logging.h"
#include "opentyr.h"
#include "palette.h"
#include "ps2.h"
#include "video_scale.h"

#include <assert.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <kernel.h>
#include <stdlib.h>
#include <string.h>

const char *const scaling_mode_names[ScalingMode_MAX] = {
	"Center",
	"Integer",
	"Fit 8:5",
	"Fit 4:3",
};

int fullscreen_display;  // Ps2VideoMode - 1
ScalingMode scaling_mode = SCALE_INTEGER;

SDL_Surface *VGAScreen, *VGAScreenSeg;
SDL_Surface *VGAScreen2;
SDL_Surface *game_screen;

SDL_Window *main_window = NULL;
SDL_PixelFormat *main_window_tex_format = NULL;

// The scaler setting selects the texture filter.

uint scaler;

const struct Scalers scalers[] = {
	{ vga_width, vga_height, NULL, NULL, "Sharp" },
	{ vga_width, vga_height, NULL, NULL, "Smooth" },
};
const uint scalers_count = COUNTOF(scalers);

const char *const ps2_video_mode_names[PS2_VIDEO_MODE_MAX] = {
	"Interlaced",
	"240p/288p",
	"480p",
};

// Cache line alignment lets the frames be written back and sent by DMA in place.
static Uint8 surfacePixels[3][vga_width * vga_height] __attribute__((aligned(64)));

static Uint32 clut[256] __attribute__((aligned(64)));

/* VRAM layout, in 8 KiB pages.  All frame buffers are 640 pixels wide, CT32. */

#define FB_WIDTH 640
#define FB_COUNT 3
#define TEX_TBW 6  // T8 needs an even buffer width; 384 is the first >= 320.
#define TEX_PAGES 12  // 384x256 in 128x64 pages
#define VRAM_PAGES 512
#define PAGE_TO_BLOCK(page) ((page) * 32)

static int fbHeight;
static int fbPages;

static GSGLOBAL *gs = NULL;

/* State shared with the vertical blank interrupt handler. */

static volatile int fbDisplayed = 0;
static volatile int fbPending = -1;
static volatile u64 fbDispfb[FB_COUNT];

static int fbDrawn = -1;  // Drawn but not yet presented.
static int texIndex = 0;
static int vblankHandlerId = -1;

#define REG_D2_CHCR (*(volatile u32 *)0x1000A000)
#define REG_D2_QWC  (*(volatile u32 *)0x1000A020)
#define REG_D2_TADR (*(volatile u32 *)0x1000A030)
#define REG_GS_CSR  (*(volatile u64 *)0x12001000)
#define CSR_FINISH  2

#define DMATAG_CNT 1
#define DMATAG_REF 3
#define DMATAG_END 7

#define PHYSICAL(p) ((u32)(p) & 0x1FFFFFFF)

static u64 chain[2 * 64] __attribute__((aligned(64)));

static int vblankHandler(int cause)
{
	(void)cause;

	const int pending = fbPending;
	if (pending >= 0)
	{
		*GS_DISPFB1 = fbDispfb[pending];
		*GS_DISPFB2 = fbDispfb[pending];
		fbDisplayed = pending;
		fbPending = -1;
	}

	ExitHandler();
	return 0;
}

static inline void waitForDma(void)
{
	while (REG_D2_CHCR & 0x100)
		;
}

static inline void waitForDraw(void)
{
	while (!(REG_GS_CSR & CSR_FINISH))
		;
}

void ps2_video_release(void)
{
	if (gs == NULL)
		return;

	waitForDma();

	if (vblankHandlerId >= 0)
	{
		DisableIntc(INTC_VBLANK_S);
		RemoveIntcHandler(INTC_VBLANK_S, vblankHandlerId);
		vblankHandlerId = -1;
	}

	REG_GS_CSR = 1 << 9;  // reset the GS
	__asm__ volatile("sync.p");
}

static void setVideoMode(void)
{
	if (gs != NULL)
	{
		waitForDma();
		if (fbDrawn >= 0)
			waitForDraw();
	}

	DI();
	fbPending = -1;
	EI();
	fbDrawn = -1;

	if (gs == NULL)
	{
		dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
		            D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
		dmaKit_chan_init(DMA_CHANNEL_GIF);

		// gsKit is only used to program the display circuit, so it needs next
		// to nothing for its draw queues.
		gs = gsKit_init_global_custom(16 * 1024, 16 * 1024);
	}

	const bool pal = gsKit_check_rom() == GS_MODE_PAL;

	switch (fullscreen_display + 1)
	{
	case PS2_VIDEO_MODE_PROGRESSIVE_LOW:
		gs->Mode = pal ? GS_MODE_PAL : GS_MODE_NTSC;
		gs->Interlace = GS_NONINTERLACED;
		gs->Field = GS_FRAME;
		fbHeight = pal ? 256 : 224;
		break;
	case PS2_VIDEO_MODE_480P:
		gs->Mode = GS_MODE_DTV_480P;
		gs->Interlace = GS_NONINTERLACED;
		gs->Field = GS_FRAME;
		fbHeight = 480;
		break;
	default:
		gs->Mode = pal ? GS_MODE_PAL : GS_MODE_NTSC;
		gs->Interlace = GS_INTERLACED;
		gs->Field = GS_FIELD;
		fbHeight = pal ? 512 : 448;
		break;
	}

	gs->Width = FB_WIDTH;
	gs->Height = fbHeight;
	gs->PSM = GS_PSM_CT32;
	gs->PSMZ = GS_PSMZ_16S;
	gs->ZBuffering = GS_SETTING_OFF;
	gs->DoubleBuffering = GS_SETTING_OFF;
	gs->Dithering = GS_SETTING_OFF;

	gsKit_init_screen(gs);

	fbPages = (FB_WIDTH / 64) * ((fbHeight + 31) / 32);
	assert(fbPages * FB_COUNT + 2 * TEX_PAGES + 1 <= VRAM_PAGES);

	for (int i = 0; i < FB_COUNT; ++i)
		fbDispfb[i] = (u64)(fbPages * i) | (u64)(FB_WIDTH / 64) << 9 | (u64)GS_PSM_CT32 << 15;

	DI();
	fbDisplayed = 0;
	*GS_DISPFB1 = fbDispfb[0];
	*GS_DISPFB2 = fbDispfb[0];
	EI();
}

void init_video(void)
{
	SDL_Surface **const surfaces[] = { &VGAScreenSeg, &VGAScreen2, &game_screen };
	for (size_t i = 0; i < COUNTOF(surfaces); ++i)
	{
		*surfaces[i] = SDL_CreateRGBSurfaceFrom(surfacePixels[i], vga_width, vga_height, 8, vga_width, 0, 0, 0, 0);
		if (*surfaces[i] == NULL)
		{
			logFatal("Failed to create surface: %s", SDL_GetError());
			exit(EXIT_FAILURE);
		}
	}
	VGAScreen = VGAScreenSeg;

	// Red in the low byte, which is what the GS wants in a CT32 CLUT.
	main_window_tex_format = SDL_AllocFormat(SDL_PIXELFORMAT_XBGR8888);

	// Way out of a video mode that the display can't show.
	if (ps2_pad_held_at_boot())
		fullscreen_display = -1;

	reinit_fullscreen(fullscreen_display);

	vblankHandlerId = AddIntcHandler(INTC_VBLANK_S, vblankHandler, 0);
	EnableIntc(INTC_VBLANK_S);

	JE_clr256(VGAScreen);
	JE_showVGA();
}

void deinit_video(void)
{
	waitForDma();

	if (vblankHandlerId >= 0)
	{
		RemoveIntcHandler(INTC_VBLANK_S, vblankHandlerId);
		vblankHandlerId = -1;
	}

	SDL_FreeFormat(main_window_tex_format);
	main_window_tex_format = NULL;

	SDL_FreeSurface(VGAScreenSeg);
	SDL_FreeSurface(VGAScreen2);
	SDL_FreeSurface(game_screen);
}

void reinit_fullscreen(int new_display)
{
	if (new_display < -1 || new_display + 1 >= PS2_VIDEO_MODE_MAX)
		new_display = -1;

	fullscreen_display = new_display;

	setVideoMode();
}

void toggle_fullscreen(void)
{
}

void video_on_win_resize(void)
{
}

bool init_scaler(unsigned int new_scaler)
{
	if (new_scaler >= scalers_count)
		return false;

	scaler = new_scaler;
	return true;
}

void set_scaler_by_name(const char *name)
{
	for (uint i = 0; i < scalers_count; ++i)
	{
		if (strcmp(name, scalers[i].name) == 0)
		{
			scaler = i;
			break;
		}
	}
}

bool set_scaling_mode_by_name(const char *name)
{
	for (int i = 0; i < ScalingMode_MAX; ++i)
	{
		if (strcmp(name, scaling_mode_names[i]) == 0)
		{
			scaling_mode = i;
			return true;
		}
	}
	return false;
}

void JE_clr256(SDL_Surface *screen)
{
	memset(screen->pixels, 0, (size_t)screen->pitch * screen->h);
}

void JE_showVGA(void)
{
	scale_and_render_screen(VGAScreen);
	present_screen();
}

// Output rectangle in frame buffer pixels.
static void calcOutputRect(SDL_Rect *rect)
{
	// The low resolution progressive modes have half as many lines, each of
	// which is twice as tall.
	const bool halfHeight = fbHeight <= 256;
	const int fullHeight = halfHeight ? fbHeight * 2 : fbHeight;

	int w, h;  // in 640x(448|480|512)

	switch (scaling_mode)
	{
	case SCALE_CENTER:
		w = vga_width;
		h = vga_height;
		break;
	case SCALE_ASPECT_8_5:
		// The whole frame buffer fills a 4:3 display.
		w = FB_WIDTH;
		h = fullHeight * 5 / 6;
		break;
	case SCALE_ASPECT_4_3:
		w = FB_WIDTH;
		h = fullHeight;
		break;
	case SCALE_INTEGER:
	default:
		w = 2 * vga_width;
		h = 2 * vga_height;
		break;
	}

	if (halfHeight)
		h /= 2;

	rect->w = w;
	rect->h = h;
	rect->x = (FB_WIDTH - w) / 2;
	rect->y = (fbHeight - h) / 2;
}

/* DMA chain building */

static u64 *chainPos;
static u64 *chainGifTag;
static u64 *chainDmaTag;

static inline void put(u64 lo, u64 hi)
{
	chainPos[0] = lo;
	chainPos[1] = hi;
	chainPos += 2;
}

static inline u64 dmaTag(u32 qwc, u32 id, const void *addr)
{
	return (u64)qwc | (u64)id << 28 | (u64)PHYSICAL(addr) << 32;
}

// Opens a block of GS register writes that is stored in the chain itself.
static void beginRegisters(void)
{
	chainDmaTag = chainPos;
	put(0, 0);
	chainGifTag = chainPos;
	put(0, 0);
}

static inline void putRegister(u8 reg, u64 value)
{
	put(value, reg);
}

static void endRegisters(u32 dmaTagId, u32 imageQwc)
{
	const u32 count = (chainPos - chainGifTag) / 2 - 1;
	chainGifTag[0] = (u64)count | (u64)(imageQwc == 0) << 15 | (u64)1 << 60;  // PACKED, one register
	chainGifTag[1] = 0xE;  // A+D

	// Header of the image data that a DMA reference will supply.
	if (imageQwc != 0)
		put((u64)imageQwc | (u64)1 << 15 | (u64)2 << 58, 0);  // IMAGE

	chainDmaTag[0] = dmaTag((chainPos - chainDmaTag) / 2 - 1, dmaTagId, NULL);
}

static void putUpload(const void *data, u32 vramBlock, u32 tbw, u32 psm, u32 w, u32 h, u32 qwc)
{
	beginRegisters();
	putRegister(GS_BITBLTBUF, GS_SETREG_BITBLTBUF(0, 0, 0, vramBlock, tbw, psm));
	putRegister(GS_TRXPOS, 0);
	putRegister(GS_TRXREG, GS_SETREG_TRXREG(w, h));
	putRegister(GS_TRXDIR, 0);
	endRegisters(DMATAG_CNT, qwc);
	put(dmaTag(qwc, DMATAG_REF, data), 0);
}

/** Sends a surface to the GS and has it drawn to a free frame buffer. */
void scale_and_render_screen(SDL_Surface *src_surface)
{
	assert(src_surface->pitch == vga_width);

	waitForDma();

	// Any buffer that is neither on screen nor queued.  The interrupt handler
	// can only make more buffers free.
	DI();
	const int displayed = fbDisplayed, pending = fbPending;
	EI();
	int fb = 0;
	while (fb == displayed || fb == pending)
		++fb;

	// In CSM1 order the 2nd and 3rd group of 8 in each 32 colors are swapped.
	for (int i = 0; i < 256; i += 32)
	{
		memcpy(&clut[i],      &rgb_palette[i],      8 * sizeof *clut);
		memcpy(&clut[i + 8],  &rgb_palette[i + 16], 8 * sizeof *clut);
		memcpy(&clut[i + 16], &rgb_palette[i + 8],  8 * sizeof *clut);
		memcpy(&clut[i + 24], &rgb_palette[i + 24], 8 * sizeof *clut);
	}

	// Alternate textures so that an upload can't touch one still being drawn.
	texIndex ^= 1;
	const u32 texBlock = PAGE_TO_BLOCK(fbPages * FB_COUNT + TEX_PAGES * texIndex);
	const u32 clutBlock = PAGE_TO_BLOCK(fbPages * FB_COUNT + TEX_PAGES * 2) + 4 * texIndex;

	SDL_Rect rect;
	calcOutputRect(&rect);

	chainPos = chain;

	putUpload(clut, clutBlock, 1, GS_PSM_CT32, 16, 16, sizeof clut / 16);
	putUpload(src_surface->pixels, texBlock, TEX_TBW, GS_PSM_T8, vga_width, vga_height, vga_width * vga_height / 16);

	beginRegisters();
	putRegister(GS_TEXFLUSH, 0);
	putRegister(GS_PRMODECONT, 1);
	putRegister(GS_COLCLAMP, 1);
	putRegister(GS_DTHE, 0);
	putRegister(GS_FBA_1, 0);
	putRegister(GS_FRAME_1, GS_SETREG_FRAME(fbPages * fb, FB_WIDTH / 64, GS_PSM_CT32, 0));
	putRegister(GS_ZBUF_1, GS_SETREG_ZBUF(0, GS_PSMZ_16S, 1));
	putRegister(GS_XYOFFSET_1, 0);
	putRegister(GS_SCISSOR_1, GS_SETREG_SCISSOR(0, FB_WIDTH - 1, 0, fbHeight - 1));
	putRegister(GS_TEST_1, GS_SETREG_TEST(0, 0, 0, 0, 0, 0, 1, 1));

	// Clear the borders.
	if (rect.w < FB_WIDTH || rect.h < fbHeight)
	{
		putRegister(GS_PRIM, GS_PRIM_PRIM_SPRITE);
		putRegister(GS_RGBAQ, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
		putRegister(GS_XYZ2, 0);
		putRegister(GS_XYZ2, GS_SETREG_XYZ(FB_WIDTH * 16, fbHeight * 16, 0));
	}

	putRegister(GS_TEX0_1, GS_SETREG_TEX0(texBlock, TEX_TBW, GS_PSM_T8, 9, 8, 0, 1,
	                                      clutBlock, GS_PSM_CT32, 0, 0, 1));
	putRegister(GS_TEX1_1, GS_SETREG_TEX1(1, 0, scaler, scaler, 0, 0, 0));
	putRegister(GS_CLAMP_1, GS_SETREG_CLAMP(2, 2, 0, vga_width - 1, 0, vga_height - 1));

	// Sample at the centers of the frame buffer pixels.
	const u32 du = vga_width * 8 / rect.w;
	const u32 dv = vga_height * 8 / rect.h;
	putRegister(GS_PRIM, GS_PRIM_PRIM_SPRITE | 1 << 4 | 1 << 8);  // textured, UV coordinates
	putRegister(GS_UV, GS_SETREG_UV(du, dv));
	putRegister(GS_XYZ2, GS_SETREG_XYZ(rect.x * 16, rect.y * 16, 0));
	putRegister(GS_UV, GS_SETREG_UV(vga_width * 16 + du, vga_height * 16 + dv));
	putRegister(GS_XYZ2, GS_SETREG_XYZ((rect.x + rect.w) * 16, (rect.y + rect.h) * 16, 0));

	putRegister(GS_FINISH, 0);
	endRegisters(DMATAG_END, 0);

	assert(chainPos <= chain + COUNTOF(chain));

	SyncDCache(src_surface->pixels, (Uint8 *)src_surface->pixels + vga_width * vga_height);
	SyncDCache(clut, clut + COUNTOF(clut));
	SyncDCache(chain, chainPos);

	REG_GS_CSR = CSR_FINISH;  // Acknowledge the previous FINISH.
	REG_D2_QWC = 0;
	REG_D2_TADR = PHYSICAL(chain);
	__asm__ volatile("sync.l");
	REG_D2_CHCR = 1 | 1 << 2 | 1 << 8;  // from memory, source chain, start

	// The game will draw to the surface as soon as this returns.  The transfer
	// takes less time than copying the surface would.
	waitForDma();

	fbDrawn = fb;
}

/** Has the last frame that was drawn shown from the next vertical blank on. */
void present_screen(void)
{
	if (fbDrawn < 0)
		return;

	waitForDraw();

	fbPending = fbDrawn;
	fbDrawn = -1;

	ps2_profile_frame();
}

// There is no window and no mouse.

void mapScreenPointToWindow(Sint32 *const inout_x, Sint32 *const inout_y)
{
	(void)inout_x, (void)inout_y;
}

void mapWindowPointToScreen(Sint32 *const inout_x, Sint32 *const inout_y)
{
	(void)inout_x, (void)inout_y;
}

void scaleWindowDistanceToScreen(Sint32 *const inout_x, Sint32 *const inout_y)
{
	(void)inout_x, (void)inout_y;
}
