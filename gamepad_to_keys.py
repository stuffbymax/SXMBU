#!/usr/bin/env python3
'''
created BY marinP/stuffbymax
description: Gamepad to keyboard mapper - supports PS3, PS4, PS5, Xbox 360, Xbox One, Xbox Series X/S
             Renamed from ps3_to_keys.py -> gamepad_to_keys.py (it maps every pad, not just PS3).
License: MIT
version: 0.0.5

NOTE: This no longer depends on the separate "uinput" python package (AUR-only
on Arch). python-evdev ships its own device-emission class, evdev.UInput,
which is all we need to synthesize key events. Only python-evdev is required
now, and it's in the official repos on every supported distro.
'''

import evdev
from evdev import UInput, ecodes as e
import sys
import time

KNOWN_CONTROLLERS = [
    "sony", "playstation", "dualshock", "dualsense", "sixaxis",
    "ps3", "ps4", "ps5", "wireless controller",
    "xbox", "microsoft", "x-box", "xinput", "360 pad",
    "xbox 360", "xbox one", "xbox series",
    "gamepad", "joystick",
]

EXCLUDE_NAMES = [
    "touchpad", "motion", "accelerometer", "gyro",
    "sensor", "rumble", "battery",
]

BTN_MAP_PS3 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    544: e.KEY_UP, 545: e.KEY_DOWN, 546: e.KEY_LEFT, 547: e.KEY_RIGHT,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7, 318: e.KEY_F8,
}

BTN_MAP_PS4 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 319: e.KEY_F9,
}

BTN_MAP_PS5 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 319: e.KEY_F9, 320: e.KEY_F10,
}

BTN_MAP_XBOX360 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7, 318: e.KEY_F8,
}

BTN_MAP_XBOXONE = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 706: e.KEY_F9,
}

BTN_MAP_XBOXSERIES = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 706: e.KEY_F9, 167: e.KEY_F10,
}

# Default axis threshold for analog-stick menu navigation.
DEFAULT_AXIS_THRESHOLD = 16000

def find_controller():
    devices = [evdev.InputDevice(path) for path in evdev.list_devices()]
    for device in devices:
        name_lower = device.name.lower()
        if any(k in name_lower for k in KNOWN_CONTROLLERS):
            if any(ex in name_lower for ex in EXCLUDE_NAMES):
                print(f"[SGBU] Skipping sub-device: {device.name}")
                continue
            caps = device.capabilities()
            if evdev.ecodes.EV_KEY in caps:
                return device
    for device in devices:
        name_lower = device.name.lower()
        if any(ex in name_lower for ex in EXCLUDE_NAMES):
            continue
        caps = device.capabilities()
        if evdev.ecodes.EV_KEY in caps and evdev.ecodes.EV_ABS in caps:
            keys = caps[evdev.ecodes.EV_KEY]
            if len(keys) >= 8:
                return device
    return None

def detect_controller_type(device):
    name_lower = device.name.lower()
    if "dualsense" in name_lower or "ps5" in name_lower:
        print("[SGBU] Detected: PS5 DualSense")
        return "ps5", BTN_MAP_PS5
    elif "dualshock 4" in name_lower or "ps4" in name_lower or "wireless controller" in name_lower:
        print("[SGBU] Detected: PS4 DualShock 4")
        return "ps4", BTN_MAP_PS4
    elif "ps3" in name_lower or "dualshock 3" in name_lower or "sixaxis" in name_lower:
        print("[SGBU] Detected: PS3 DualShock 3 / Sixaxis")
        return "ps3", BTN_MAP_PS3
    elif "series" in name_lower or "xbox series" in name_lower:
        print("[SGBU] Detected: Xbox Series X/S")
        return "xboxseries", BTN_MAP_XBOXSERIES
    elif "xbox one" in name_lower or "xbone" in name_lower:
        print("[SGBU] Detected: Xbox One")
        return "xboxone", BTN_MAP_XBOXONE
    elif "xbox 360" in name_lower or "360 pad" in name_lower or "xinput" in name_lower:
        print("[SGBU] Detected: Xbox 360")
        return "xbox360", BTN_MAP_XBOX360
    elif "xbox" in name_lower or "microsoft" in name_lower or "x-box" in name_lower:
        print(f"[SGBU] Detected: Xbox (generic) — using Xbox One map")
        return "xboxone", BTN_MAP_XBOXONE
    else:
        print(f"[SGBU] Unknown controller '{device.name}', using PS4 button map")
        return "ps4", BTN_MAP_PS4

stick_state = {"left_x": 0, "left_y": 0}

def handle_analog(ui, code, value, threshold):
    if code == evdev.ecodes.ABS_X:
        stick_state["left_x"] = value
    elif code == evdev.ecodes.ABS_Y:
        stick_state["left_y"] = value
    else:
        return
    lx = stick_state["left_x"]
    ly = stick_state["left_y"]
    if lx < -threshold:
        ui.write(e.EV_KEY, e.KEY_LEFT, 1); ui.write(e.EV_KEY, e.KEY_LEFT, 0); ui.syn()
    elif lx > threshold:
        ui.write(e.EV_KEY, e.KEY_RIGHT, 1); ui.write(e.EV_KEY, e.KEY_RIGHT, 0); ui.syn()
    if ly < -threshold:
        ui.write(e.EV_KEY, e.KEY_UP, 1); ui.write(e.EV_KEY, e.KEY_UP, 0); ui.syn()
    elif ly > threshold:
        ui.write(e.EV_KEY, e.KEY_DOWN, 1); ui.write(e.EV_KEY, e.KEY_DOWN, 0); ui.syn()

def handle_hat(ui, code, value):
    if code == evdev.ecodes.ABS_HAT0Y:
        if value == -1:
            ui.write(e.EV_KEY, e.KEY_UP, 1); ui.write(e.EV_KEY, e.KEY_UP, 0); ui.syn()
        elif value == 1:
            ui.write(e.EV_KEY, e.KEY_DOWN, 1); ui.write(e.EV_KEY, e.KEY_DOWN, 0); ui.syn()
    elif code == evdev.ecodes.ABS_HAT0X:
        if value == -1:
            ui.write(e.EV_KEY, e.KEY_LEFT, 1); ui.write(e.EV_KEY, e.KEY_LEFT, 0); ui.syn()
        elif value == 1:
            ui.write(e.EV_KEY, e.KEY_RIGHT, 1); ui.write(e.EV_KEY, e.KEY_RIGHT, 0); ui.syn()

def main():
    print("[SGBU] gamepad_to_keys.py v0.0.5 starting...")
    print("[SGBU] Supports: PS3 / PS4 / PS5 / Xbox 360 / Xbox One / Xbox Series X|S")
    device = None
    for attempt in range(10):
        device = find_controller()
        if device:
            break
        print(f"[SGBU] No controller found, retrying ({attempt+1}/10)...")
        time.sleep(2)
    if not device:
        print("[SGBU] No controller found after retries. Exiting.")
        sys.exit(1)
    print(f"[SGBU] Using: {device.path} — {device.name}")
    ctrl_type, btn_map = detect_controller_type(device)
    threshold = DEFAULT_AXIS_THRESHOLD
    print(f"[SGBU] Analog navigation threshold: {threshold}")

    # evdev's own UInput class replaces the old separate "uinput" package.
    capabilities = {
        e.EV_KEY: [
            e.KEY_ENTER, e.KEY_ESC, e.KEY_BACKSPACE, e.KEY_SPACE,
            e.KEY_UP, e.KEY_DOWN, e.KEY_LEFT, e.KEY_RIGHT,
            e.KEY_TAB,
            e.KEY_F1, e.KEY_F2, e.KEY_F3, e.KEY_F4,
            e.KEY_F5, e.KEY_F6, e.KEY_F7, e.KEY_F8,
            e.KEY_F9, e.KEY_F10,
        ]
    }
    try:
        ui = UInput(capabilities, name="sgbu-gamepad-to-keys")
    except Exception as ex:
        print(f"[SGBU] Failed to create uinput device: {ex}")
        print("[SGBU] Make sure the uinput kernel module is loaded: sudo modprobe uinput")
        sys.exit(1)

    try:
        device.grab()
        print(f"[SGBU] Controller grabbed ({ctrl_type} mode). Press Ctrl+C to stop.")
        for event in device.read_loop():
            if event.type == evdev.ecodes.EV_KEY:
                key = btn_map.get(event.code)
                if key is not None:
                    ui.write(e.EV_KEY, key, event.value)
                    ui.syn()
            elif event.type == evdev.ecodes.EV_ABS:
                if event.code in (evdev.ecodes.ABS_HAT0X, evdev.ecodes.ABS_HAT0Y):
                    handle_hat(ui, event.code, event.value)
                elif event.code in (evdev.ecodes.ABS_X, evdev.ecodes.ABS_Y):
                    handle_analog(ui, event.code, event.value, threshold)
    except KeyboardInterrupt:
        print("\n[SGBU] Mapper stopped.")
    except Exception as ex:
        print(f"[SGBU] Error: {ex}")
    finally:
        try:
            device.ungrab()
        except Exception:
            pass
        ui.close()

if __name__ == "__main__":
    main()
