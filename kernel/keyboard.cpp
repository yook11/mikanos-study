#include "message.hpp"
#include <cstdint>
#include <queue>
#include "usb/classdriver/keyboard.hpp"
#include "task.hpp"

namespace {

// モディファイアキーのビット位置（USB HID キーボードのレポート 1 バイト目）
const int kLControlBitMask = 0b00000001u;
const int kLShiftBitMask   = 0b00000010u;
const int kLAltBitMask     = 0b00000100u;
const int kLGUIBitMask     = 0b00001000u;
const int kRControlBitMask = 0b00010000u;
const int kRShiftBitMask   = 0b00100000u;
const int kRAltBitMask     = 0b01000000u;
const int kRGUIBitMask     = 0b10000000u;

// USB HID キーコード（Usage ID）→ ASCII 文字の対応表（US 配列、シフトなし）
// 添字がキーコード、値がそのキーで入力される文字。文字にならないキーは 0。
const char keycode_map[256] = {
    0,    0,    0,    0,    'a',  'b',  'c',  'd',  // 0x00
    'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  // 0x08
    'm',  'n',  'o',  'p',  'q',  'r',  's',  't',  // 0x10
    'u',  'v',  'w',  'x',  'y',  'z',  '1',  '2',  // 0x18
    '3',  '4',  '5',  '6',  '7',  '8',  '9',  '0',  // 0x20
    '\n', 0x1b, '\b', '\t', ' ',  '-',  '=',  '[',  // 0x28 Enter, Esc, BS, Tab, Space
    ']',  '\\', '#',  ';',  '\'', '`',  ',',  '.',  // 0x30
    '/',  0,    0,    0,    0,    0,    0,    0,    // 0x38 CapsLock, F1-F6
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x40 F7-F12, PrintScreen, ScrollLock
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x48 Pause, Insert, Home, PageUp, Delete, End, PageDown, →
    0,    0,    0,    0,    '/',  '*',  '-',  '+',  // 0x50 ←, ↓, ↑, NumLock, テンキー
    '\n', '1',  '2',  '3',  '4',  '5',  '6',  '7',  // 0x58 テンキー
    '8',  '9',  '0',  '.',  '\\', 0,    0,    '=',  // 0x60 テンキー, 非 US の '\'
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x68
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x70
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x78
    0,    0,    0,    0,    0,    0,    0,    '\\', // 0x80 0x87: 日本語配列の「ろ」キー
    0,    '\\', 0,    0,    0,    0,    0,    0,    // 0x88 0x89: 日本語配列の「¥」キー
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x90
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x98
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xa0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xa8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xb0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xb8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xc0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xc8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xd0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xd8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xe0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xe8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xf0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xf8
};

// Shift を押しているときの対応表（US 配列）
// 並びは keycode_map と同じで、Shift で文字が変わるところだけが違う。
const char keycode_map_shifted[256] = {
    0,    0,    0,    0,    'A',  'B',  'C',  'D',  // 0x00
    'E',  'F',  'G',  'H',  'I',  'J',  'K',  'L',  // 0x08
    'M',  'N',  'O',  'P',  'Q',  'R',  'S',  'T',  // 0x10
    'U',  'V',  'W',  'X',  'Y',  'Z',  '!',  '@',  // 0x18
    '#',  '$',  '%',  '^',  '&',  '*',  '(',  ')',  // 0x20
    '\n', 0x1b, '\b', '\t', ' ',  '_',  '+',  '{',  // 0x28 Enter, Esc, BS, Tab, Space
    '}',  '|',  '~',  ':',  '"',  '~',  '<',  '>',  // 0x30
    '?',  0,    0,    0,    0,    0,    0,    0,    // 0x38 CapsLock, F1-F6
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x40 F7-F12, PrintScreen, ScrollLock
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x48 Pause, Insert, Home, PageUp, Delete, End, PageDown, →
    0,    0,    0,    0,    '/',  '*',  '-',  '+',  // 0x50 ←, ↓, ↑, NumLock, テンキー
    '\n', '1',  '2',  '3',  '4',  '5',  '6',  '7',  // 0x58 テンキー
    '8',  '9',  '0',  '.',  '|',  0,    0,    '=',  // 0x60 テンキー, 非 US の '\'
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x68
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x70
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x78
    0,    0,    0,    0,    0,    0,    0,    '_',  // 0x80 0x87: 日本語配列の「ろ」キー
    0,    '|',  0,    0,    0,    0,    0,    0,    // 0x88 0x89: 日本語配列の「¥」キー
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x90
    0,    0,    0,    0,    0,    0,    0,    0,    // 0x98
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xa0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xa8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xb0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xb8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xc0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xc8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xd0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xd8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xe0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xe8
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xf0
    0,    0,    0,    0,    0,    0,    0,    0,    // 0xf8
};

} // namespace

void InitializeKeyboard() {
    usb::HIDKeyboardDriver::default_observer =
        [](uint8_t modifier, uint8_t keycode) {
            const bool shift = (modifier & (kLShiftBitMask | kRShiftBitMask)) != 0;
            char ascii = keycode_map[keycode];
            if (shift) {
                ascii = keycode_map_shifted[keycode];
            }
            Message msg{Message::kKeyPush};
            msg.arg.keyboard.modifier = modifier;
            msg.arg.keyboard.keycode = keycode;
            msg.arg.keyboard.ascii = ascii;
            task_manager->SendMessage(kMainTaskID, msg);
    };
}

