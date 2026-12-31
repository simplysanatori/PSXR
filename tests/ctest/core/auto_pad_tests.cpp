// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

// InputManager::SetAutoPads: a gamepad plays as controller 1 before anything is bound, whatever its
// player number, and a binding made by hand wins. The gamepads are SDL's own virtual ones.
#include "Host.h"
#include "Input/InputManager.h"
#include "LayeredSettingsInterface.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Pad/PadDualshock2.h"
#include "common/MemorySettingsInterface.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>
#include <mutex>
#include <string>
#include <vector>

namespace
{
	struct VirtualPad
	{
		SDL_JoystickID id = 0;
		SDL_Joystick* joystick = nullptr;
		u32 rumbles = 0;

		void Add(u16 vendor, u16 product, const char* name, SDL_JoystickType type = SDL_JOYSTICK_TYPE_GAMEPAD)
		{
			SDL_VirtualJoystickDesc desc;
			SDL_INIT_INTERFACE(&desc);
			desc.type = static_cast<Uint16>(type);
			desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
			desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
			desc.vendor_id = vendor;
			desc.product_id = product;
			desc.name = name;
			desc.userdata = this;
			desc.Rumble = [](void* pad, Uint16, Uint16) {
				static_cast<VirtualPad*>(pad)->rumbles++;
				return true;
			};
			id = SDL_AttachVirtualJoystick(&desc);
			joystick = SDL_OpenJoystick(id);
			Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
			Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
		}
		void Remove()
		{
			if (joystick)
				SDL_CloseJoystick(joystick);
			if (id)
				SDL_DetachVirtualJoystick(id);
			joystick = nullptr;
			id = 0;
		}
		void Button(SDL_GamepadButton button, bool down) { SDL_SetJoystickVirtualButton(joystick, button, down); }
		void Axis(SDL_GamepadAxis axis, int value) { SDL_SetJoystickVirtualAxis(joystick, axis, static_cast<Sint16>(value)); }
	};

	class AutoPads : public testing::Test
	{
	protected:
		void SetUp() override
		{
			m_old_base = Host::Internal::GetBaseSettingsLayer();
			SetBase(&m_base);
			m_base.SetBoolValue("InputSources", "SDL", true);
			m_base.SetStringValue("Pad1", "Type", "DualShock2");
			m_base.SetStringValue("Pad1", "Cross", "Keyboard/K"); // a first run
			InputManager::SetAutoPads([this](u16 vendor, u16 product) { return vendor != m_kept_out; });
			{
				std::unique_lock lock(m_mutex);
				InputManager::ReloadSources(*Host::GetSettingsInterface(), lock);
			}
			Pad::LoadConfig(*Host::GetSettingsInterface());
			ReloadBindings();
		}

		void TearDown() override
		{
			for (VirtualPad& pad : m_pads)
				pad.Remove();
			Poll();
			InputManager::SetAutoPads({});
			m_base.ClearSection("Pad1");
			ReloadBindings();
			Pad::Shutdown();
			InputManager::CloseSources();
			SetBase(m_old_base);
		}

		static void SetBase(SettingsInterface* base)
		{
			std::unique_lock lock = Host::GetSettingsLock();
			Host::Internal::ClearBaseAndSecretsSettingsLayers();
			if (base)
				Host::Internal::SetBaseSettingsLayer(base);
		}

		void ReloadBindings()
		{
			SettingsInterface& si = *Host::GetSettingsInterface();
			InputManager::ReloadBindings(si, si, si, false, false);
		}

		// SDL tells a new gamepad, and its state, over a few polls.
		static void Poll()
		{
			for (int i = 0; i < 4; i++)
				InputManager::PollSources();
		}

		// SDL-0, or the next one beside a real joystick.
		static std::string DeviceOf(const std::string_view part)
		{
			for (const auto& [id, name] : InputManager::EnumerateDevices())
				if (name.find(part) != std::string::npos)
					return id;
			return {};
		}

		static float Game(u32 input) { return Pad::GetPad(0)->GetEffectiveInput(input); }

		std::mutex m_mutex;
		MemorySettingsInterface m_base;
		SettingsInterface* m_old_base = nullptr;
		VirtualPad m_pads[3];
		u16 m_kept_out = 0;
	};
} // namespace

TEST_F(AutoPads, SwitchProPlaysUnbound)
{
	m_pads[0].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, true); // B on it: Cross by place
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_CROSS), 0.9f);
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
	m_pads[0].Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MAX); // ZL, a digital one
	m_pads[0].Axis(SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MIN);
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_CROSS), 0.0f);
	EXPECT_GT(Game(PadDualshock2::PAD_L2), 0.9f);
	EXPECT_LT(Game(PadDualshock2::PAD_L_LEFT), -0.9f);
	EXPECT_GT(Game(PadDualshock2::PAD_START), 0.9f);
	InputManager::SetPadVibrationIntensity(0, 1.0f, 0.5f);
	EXPECT_GT(m_pads[0].rumbles, 0u);
	// Nothing goes to the settings.
	EXPECT_EQ(m_base.GetStringValue("Pad1", "Cross"), "Keyboard/K");
	EXPECT_EQ(m_base.GetStringValue("Pad1", "Start"), "");
	// Gone with a button held.
	m_pads[0].Remove();
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_START), 0.0f);
	// And back.
	m_pads[0].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_EAST, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_CIRCLE), 0.9f);
}

TEST_F(AutoPads, EveryPadAndTheRestingOneLetsGoOfNothing)
{
	m_pads[0].Add(0x057e, 0x2007, "Joy-Con (R)");
	m_pads[1].Add(0x045e, 0x028e, "Xbox 360 Controller");
	Poll();
	m_pads[1].Axis(SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MAX);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_L_RIGHT), 0.9f);
	m_pads[0].Axis(SDL_GAMEPAD_AXIS_LEFTX, 300); // its stick rests a little off the middle
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_L_RIGHT), 0.9f);
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_NORTH, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_TRIANGLE), 0.9f);
}

TEST_F(AutoPads, BindingsMadeByHandWin)
{
	// Controller 1 bound to the first pad: the second stays out until the first is gone.
	m_pads[0].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	const std::string device = DeviceOf("Switch");
	ASSERT_FALSE(device.empty());
	m_base.SetStringValue("Pad1", "Square", (device + "/FaceSouth").c_str());
	ReloadBindings();
	m_pads[1].Add(0x045e, 0x028e, "Xbox 360 Controller");
	Poll();
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_SQUARE), 0.9f);
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_CROSS), 0.0f);
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_START), 0.0f);
	m_pads[0].Remove();
	Poll();
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, false);
	Poll();
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_START), 0.9f);
}

TEST_F(AutoPads, AnotherPadLetsGoOfNothing)
{
	m_pads[0].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_CROSS), 0.9f);
	// Plugged in and out while Cross is held.
	m_pads[1].Add(0x045e, 0x028e, "Xbox 360 Controller");
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_CROSS), 0.9f);
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_START), 0.9f);
	m_pads[1].Remove();
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_START), 0.0f);
	EXPECT_GT(Game(PadDualshock2::PAD_CROSS), 0.9f);
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_CROSS), 0.0f);
}

TEST_F(AutoPads, NumberTakenByAJoystick)
{
	// Mapped as this number once, now a keyboard's own joystick has it: the pad plays all the same.
	m_pads[0].Add(0x1234, 0x5678, "Keyboard System Control", SDL_JOYSTICK_TYPE_UNKNOWN);
	Poll();
	const std::string device = DeviceOf("System Control");
	ASSERT_FALSE(device.empty());
	m_base.SetStringValue("Pad1", "Square", (device + "/FaceSouth").c_str());
	ReloadBindings();
	m_pads[1].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
	Poll();
	EXPECT_GT(Game(PadDualshock2::PAD_CROSS), 0.9f);
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
	// Its own buttons bound by hand: that is controller 1.
	m_base.SetStringValue("Pad1", "Square", (device + "/JoyButton0").c_str());
	ReloadBindings();
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_START), 0.0f);
}

TEST_F(AutoPads, KeptOut)
{
	m_kept_out = 0x28de;
	m_pads[0].Add(0x28de, 0x11ff, "Steam Virtual Gamepad");
	m_pads[1].Add(0x057e, 0x2009, "Nintendo Switch Pro Controller");
	Poll();
	m_pads[0].Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
	m_pads[1].Button(SDL_GAMEPAD_BUTTON_START, true);
	Poll();
	EXPECT_FLOAT_EQ(Game(PadDualshock2::PAD_CROSS), 0.0f);
	EXPECT_GT(Game(PadDualshock2::PAD_START), 0.9f);
}
