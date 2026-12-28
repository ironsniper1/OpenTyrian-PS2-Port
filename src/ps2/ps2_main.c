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
 * PlayStation 2 startup and system services.
 */
#include "ps2.h"

#include "config.h"
#include "joystick.h"
#include "logging.h"
#include "opentyr.h"

#include <debug.h>
#include <iopcontrol.h>
#include <kernel.h>
#include <math.h>
#include <ps2_cdfs_driver.h>
#include <ps2_fileXio_driver.h>
#include <ps2_filesystem_driver.h>
#include <ps2_memcard_driver.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#undef main  // SDL_main.h renames main() of the game to SDL_main().

char ps2_base_path[256] = "";
char ps2_user_path[256] = "";

#define MEMORY_CARD_PATH "mc0:/OPENTYRIAN"

static bool hasPrefix(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

static void initPaths(const char *executable)
{
	if (executable == NULL || executable[0] == '\0')
		executable = "host:";

	if (hasPrefix(executable, "cdrom") || hasPrefix(executable, "cdfs"))
	{
		// Read-only, so saves have to go elsewhere.
		strcpy(ps2_base_path, "cdfs:/");
		strcpy(ps2_user_path, MEMORY_CARD_PATH);
		return;
	}

	snprintf(ps2_base_path, sizeof ps2_base_path, "%s", executable);
	for (char *c = ps2_base_path; *c != '\0'; ++c)
		if (*c == '\\')
			*c = '/';

	// Cut after the last separator.
	char *end = strrchr(ps2_base_path, '/');
	if (end == NULL)
		end = strrchr(ps2_base_path, ':');
	if (end != NULL)
		end[1] = '\0';
	else
		ps2_base_path[0] = '\0';

	// Keep the slash of "mass:/", but not that of "mass:/dir/".
	strcpy(ps2_user_path, ps2_base_path);
	size_t len = strlen(ps2_user_path);
	if (len >= 2 && ps2_user_path[len - 1] == '/' && ps2_user_path[len - 2] != ':')
		ps2_user_path[len - 1] = '\0';
}

// SDL's own function also appends every message to SDL_Log.txt.
static void logOutput(void *userdata, int category, SDL_LogPriority priority, const char *message)
{
	(void)userdata, (void)category;

	static const char *const names[SDL_NUM_LOG_PRIORITIES] = {
		"", "VERBOSE", "DEBUG", "INFO", "WARN", "ERROR", "CRITICAL",
	};
	printf("%s: %s\n", names[priority], message);
}

int main(int argc, char *argv[])
{
	const char *const executable = argc > 0 ? argv[0] : NULL;

	sceSifInitRpc(0);

	// Start from a clean I/O processor, unless the program is being run from a
	// development host whose driver lives there.
	if (executable != NULL && !hasPrefix(executable, "host"))
	{
		while (!SifIopReset("", 0))
			;
		while (!SifIopSync())
			;
		sceSifInitRpc(0);
	}

	sbv_patch_enable_lmb();
	sbv_patch_disable_prefix_check();

	// Let the audio thread preempt the game.
	ChangeThreadPriority(GetThreadId(), 0x50);

	initPaths(executable);

	// Load drivers for the boot device and the memory card, and no others;
	// probing for hard disks and the like takes seconds.
	init_fileXio_driver();
	if (hasPrefix(ps2_base_path, "cdfs:"))
		init_cdfs_driver();
	else
		init_only_boot_ps2_filesystem_driver();
	init_memcard_driver(true);

	if (!hasPrefix(ps2_base_path, "cdfs:") && ps2_base_path[0] != '\0')
		waitUntilDeviceIsReady(ps2_base_path);

	ps2_pad_init();

	SDL_SetMainReady();
	SDL_LogSetOutputFunction(logOutput, NULL);

	return SDL_main(argc > 0 ? 1 : 0, argv);
}

void ps2_save_all(void)
{
	for (int j = 0; j < joysticks; ++j)
		save_joystick_assignments(&opentyrian_config, j);

	saveConfiguration();
	saveSaves();
}

void ps2_fatal_screen(const char *message)
{
	ps2_video_release();
	init_scr();
	scr_printf("\n\n  OpenTyrian\n\n ");

	// Wrap at word boundaries; the console is 80 columns wide, but the edges may
	// not be visible.
	int column = 0;
	for (const char *word = message + strspn(message, " \r\n"); *word != '\0'; )
	{
		const int len = strcspn(word, " \r\n");
		if (column > 0 && column + 1 + len > 60)
		{
			scr_printf("\n ");
			column = 0;
		}
		scr_printf(" %.*s", len, word);
		column += 1 + len;
		word += len;
		word += strspn(word, " \r\n");
	}
	scr_printf("\n");
	scr_printf("\n  Looked for game data in: %sdata\n", ps2_base_path);

	SleepThread();
}

/*
 * Sound effects are 11025 Hz.  SDL's converter resamples in double precision,
 * which the EE has to emulate, so use a small windowed sinc filter instead.
 */

enum
{
	FILTER_TAPS = 8,
	FILTER_PHASES = 64,
};

Sint16 *ps2_convert_sound(const Sint8 *in, size_t count, int outRate, size_t *outCount)
{
	enum { IN_RATE = 11025 };

	static Sint16 filter[FILTER_PHASES][FILTER_TAPS];  // 1.14 fixed point
	static bool filterReady = false;
	if (!filterReady)
	{
		filterReady = true;

		for (int phase = 0; phase < FILTER_PHASES; ++phase)
		{
			float taps[FILTER_TAPS];
			float sum = 0.0f;
			for (int tap = 0; tap < FILTER_TAPS; ++tap)
			{
				const float x = tap - (FILTER_TAPS / 2 - 1) - (float)phase / FILTER_PHASES;
				const float px = 3.14159265f * x;
				const float sinc = fabsf(x) < 1e-4f ? 1.0f : sinf(px) / px;
				const float window = 0.5f + 0.5f * cosf(px / (FILTER_TAPS / 2));
				taps[tap] = sinc * window;
				sum += taps[tap];
			}
			for (int tap = 0; tap < FILTER_TAPS; ++tap)
				filter[phase][tap] = (Sint16)roundf(taps[tap] / sum * 16384.0f);
		}
	}

	*outCount = (size_t)((Uint64)count * outRate / IN_RATE);
	Sint16 *const out = malloc(MAX(*outCount, 1) * sizeof *out);
	if (out == NULL)
	{
		*outCount = 0;
		return NULL;
	}

	const Uint32 step = (Uint32)(((Uint64)IN_RATE << 16) / outRate);
	Uint32 frac = 0;
	int pos = 0;

	for (size_t i = 0; i < *outCount; ++i)
	{
		const Sint16 *const taps = filter[frac >> 10];
		Sint32 sum = 0;
		const int first = pos - (FILTER_TAPS / 2 - 1);
		if (first >= 0 && first + FILTER_TAPS <= (int)count)
		{
			const Sint8 *const s = &in[first];
			sum = s[0] * taps[0] + s[1] * taps[1] + s[2] * taps[2] + s[3] * taps[3] +
			      s[4] * taps[4] + s[5] * taps[5] + s[6] * taps[6] + s[7] * taps[7];
		}
		else
		{
			for (int tap = 0; tap < FILTER_TAPS; ++tap)
				if (first + tap >= 0 && first + tap < (int)count)
					sum += in[first + tap] * taps[tap];
		}
		sum >>= 14 - 8;
		out[i] = MIN(MAX(-32768, sum), 32767);

		frac += step;
		pos += frac >> 16;
		frac &= 0xFFFF;
	}

	return out;
}

#ifdef PS2_PROFILE

volatile Uint32 ps2_profile_audio_cycles = 0;
volatile Uint32 ps2_profile_audio_samples = 0;
volatile Uint32 ps2_profile_idle_cycles = 0;

void ps2_profile_delay(Uint32 ms)
{
	const Uint32 start = ps2_cycles();
	const Uint32 audioStart = ps2_profile_audio_cycles;
	(SDL_Delay)(ms);
	// Audio that ran during the delay isn't idle time.
	ps2_profile_idle_cycles += (ps2_cycles() - start) - (ps2_profile_audio_cycles - audioStart);
}

void ps2_profile_frame(void)
{
	enum { EE_MHZ = 295, FRAMES = 70 };

	static int frames = 0;
	static Uint32 lastFrame = 0, idleAtLast = 0, audioAtLast = 0;
	static Uint32 busySum = 0, busyMax = 0;
	static Uint32 start = 0, audioStart = 0, samplesStart = 0;

	const Uint32 now = ps2_cycles();
	const Uint32 idle = ps2_profile_idle_cycles, audio = ps2_profile_audio_cycles;
	const Uint32 busy = (now - lastFrame) - (idle - idleAtLast) - (audio - audioAtLast);
	lastFrame = now;
	idleAtLast = idle;
	audioAtLast = audio;

	if (frames > 0)
	{
		busySum += busy / EE_MHZ;
		busyMax = MAX(busyMax, busy / EE_MHZ);
	}

	if (++frames > FRAMES)
	{
		const Uint32 total = (now - start) / EE_MHZ;
		const Uint32 audioTotal = (audio - audioStart) / EE_MHZ;
		printf("PROFILE fps=%lu.%lu game_us avg=%lu max=%lu audio=%lu.%lu%% samples=%lu\n",
		       (unsigned long)(FRAMES * 1000000u / total), (unsigned long)(FRAMES * 10000000ull / total % 10),
		       (unsigned long)(busySum / FRAMES), (unsigned long)busyMax,
		       (unsigned long)(audioTotal * 100ull / total), (unsigned long)(audioTotal * 1000ull / total % 10),
		       (unsigned long)(ps2_profile_audio_samples - samplesStart));
		frames = 0;
	}
	if (frames == 0)
	{
		frames = 1;
		busySum = busyMax = 0;
		start = now;
		audioStart = audio;
		samplesStart = ps2_profile_audio_samples;
	}
}

#endif
