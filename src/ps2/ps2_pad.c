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
 * Controller input through libpad.  Both ports always exist, so a controller
 * can be plugged in, or swapped, at any time.
 */
#include "ps2.h"

#include "logging.h"
#include "opentyr.h"

#include <libpad.h>
#include <ps2_joystick_driver.h>
#include <string.h>

struct Ps2Pad
{
	int port;
	bool open;
	bool configured;
	Uint16 buttons;  // PAD_* of pressed buttons
	Sint16 axes[PS2_PAD_AXES];
};

static Ps2Pad pads[PS2_PAD_PORTS];

static char padArea[PS2_PAD_PORTS][256] __attribute__((aligned(64)));

static bool heldAtBoot = false;

// The first six are the default actions, in the order of Joystick.action.
static const Uint16 buttonMap[PS2_PAD_BUTTONS] =
{
	PAD_CROSS,     // 1: fire
	PAD_CIRCLE,    // 2: change fire
	PAD_L1,        // 3: left sidekick
	PAD_R1,        // 4: right sidekick
	PAD_START,     // 5: menu
	PAD_SELECT,    // 6: pause
	PAD_SQUARE,    // 7
	PAD_TRIANGLE,  // 8
	PAD_L2,        // 9
	PAD_R2,        // 10
	PAD_L3,        // 11
	PAD_R3,        // 12
};

static void updatePad(Ps2Pad *pad)
{
	pad->buttons = 0;
	memset(pad->axes, 0, sizeof pad->axes);

	if (!pad->open)
		return;

	const int state = padGetState(pad->port, 0);
	if (state == PAD_STATE_DISCONN)
	{
		pad->configured = false;
		return;
	}
	if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1)
		return;

	if (!pad->configured)
	{
		// Turn on the sticks, if the controller has any.
		pad->configured = true;
		if (padInfoMode(pad->port, 0, PAD_MODETABLE, -1) > 0)
		{
			padSetMainMode(pad->port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_UNLOCK);
			return;
		}
	}

	struct padButtonStatus status;
	if (padRead(pad->port, 0, &status) == 0)
		return;

	pad->buttons = 0xFFFF ^ status.btns;

	const int type = status.mode >> 4;
	if (type == PAD_TYPE_DUALSHOCK || type == PAD_TYPE_ANALOG)
	{
		const Uint8 raw[PS2_PAD_AXES] = { status.ljoy_h, status.ljoy_v, status.rjoy_h, status.rjoy_v };
		for (int i = 0; i < PS2_PAD_AXES; ++i)
			pad->axes[i] = MAX(-32767, (raw[i] - 128) * 32767 / 127);
	}
}

void ps2_pad_init(void)
{
	if (init_joystick_driver(true) < 0)
	{
		logError("Failed to load controller drivers.");
		return;
	}

	for (int port = 0; port < PS2_PAD_PORTS; ++port)
	{
		pads[port].port = port;
		pads[port].open = padPortOpen(port, 0, padArea[port]) != 0;
		if (!pads[port].open)
			logError("Failed to open controller port %d.", port + 1);
	}

	// The first controller takes a moment to be recognized.
	for (int i = 0; i < 50; ++i)
	{
		ps2_pad_update();
		if (pads[0].configured && padGetState(0, 0) == PAD_STATE_STABLE)
			break;
		SDL_Delay(10);
	}
	SDL_Delay(20);
	ps2_pad_update();
	heldAtBoot = (pads[0].buttons & PAD_TRIANGLE) != 0;
}

bool ps2_pad_held_at_boot(void)
{
	return heldAtBoot;
}

void ps2_pad_update(void)
{
	for (int port = 0; port < PS2_PAD_PORTS; ++port)
		updatePad(&pads[port]);
}

Ps2Pad *ps2_pad_open(int port)
{
	return port >= 0 && port < PS2_PAD_PORTS ? &pads[port] : NULL;
}

const char *ps2_pad_name(const Ps2Pad *pad)
{
	return pad->port == 0 ? "Controller 1" : "Controller 2";
}

Sint16 ps2_pad_axis(const Ps2Pad *pad, int axis)
{
	return axis >= 0 && axis < PS2_PAD_AXES ? pad->axes[axis] : 0;
}

Uint8 ps2_pad_button(const Ps2Pad *pad, int button)
{
	return button >= 0 && button < PS2_PAD_BUTTONS && (pad->buttons & buttonMap[button]) != 0;
}

Uint8 ps2_pad_hat(const Ps2Pad *pad, int hat)
{
	if (hat != 0)
		return SDL_HAT_CENTERED;

	return (pad->buttons & PAD_UP    ? SDL_HAT_UP    : 0) |
	       (pad->buttons & PAD_RIGHT ? SDL_HAT_RIGHT : 0) |
	       (pad->buttons & PAD_DOWN  ? SDL_HAT_DOWN  : 0) |
	       (pad->buttons & PAD_LEFT  ? SDL_HAT_LEFT  : 0);
}
