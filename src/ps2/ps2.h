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
#ifndef PS2_H
#define PS2_H

#include "SDL.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum
{
	PS2_VIDEO_MODE_INTERLACED = 0,
	PS2_VIDEO_MODE_PROGRESSIVE_LOW,
	PS2_VIDEO_MODE_480P,
	PS2_VIDEO_MODE_MAX
} Ps2VideoMode;

extern const char *const ps2_video_mode_names[PS2_VIDEO_MODE_MAX];

// Directory of the executable, with a trailing slash.
extern char ps2_base_path[256];
// Directory for saved games and settings, without a trailing slash.
extern char ps2_user_path[256];

// Writes everything that upstream only writes when the program is quit.
// Consoles are switched off, not quit.
void ps2_save_all(void);

void ps2_fatal_screen(const char *message);

// Hands the display back in its reset state.
void ps2_video_release(void);

// Converts 8-bit 11025 Hz mono samples.  Returned buffer is malloc'd.
Sint16 *ps2_convert_sound(const Sint8 *in, size_t count, int outRate, size_t *outCount);

// Controllers.  Shaped like the SDL joystick API that joystick.c uses.

enum
{
	PS2_PAD_PORTS = 2,
	PS2_PAD_AXES = 4,
	PS2_PAD_BUTTONS = 12,
	PS2_PAD_HATS = 1,
};

typedef struct Ps2Pad Ps2Pad;

void ps2_pad_init(void);
void ps2_pad_update(void);
Ps2Pad *ps2_pad_open(int port);
const char *ps2_pad_name(const Ps2Pad *pad);
Sint16 ps2_pad_axis(const Ps2Pad *pad, int axis);
Uint8 ps2_pad_button(const Ps2Pad *pad, int button);
Uint8 ps2_pad_hat(const Ps2Pad *pad, int hat);
// Whether Triangle was held while the program started.
bool ps2_pad_held_at_boot(void);

// Profiling (make -f Makefile.ps2 PROFILE=1).  Printed to the EE console.

static inline Uint32 ps2_cycles(void)
{
	Uint32 cycles;
	__asm__ volatile("mfc0 %0, $9" : "=r"(cycles));
	return cycles;
}

#ifdef PS2_PROFILE
extern volatile Uint32 ps2_profile_audio_cycles;
extern volatile Uint32 ps2_profile_audio_samples;
extern volatile Uint32 ps2_profile_idle_cycles;
void ps2_profile_frame(void);
void ps2_profile_delay(Uint32 ms);
#else
static inline void ps2_profile_frame(void) { }
#endif

#endif /* PS2_H */
