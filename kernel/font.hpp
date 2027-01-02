#pragma once

#include <cstdint>
#include <utility>
#include "graphics.hpp"

void WriteAscii(PixelWriter& writer, Vector2D<int> pos, char c, const PixelColor& color);
void WriteString(PixelWriter& writer, Vector2D<int> pos, const char* s, const PixelColor& color);

// UTF-8 の 1 バイト目から、その文字が全部で何バイトかを返す（不正なら 0）
int CountUTF8Size(uint8_t c);
// UTF-8 の 1 文字を Unicode の番号に変換し、番号とバイト数を返す（不正なら {0, 0}）
std::pair<char32_t, int> ConvertUTF8To32(const char* u8);
// 半角（ASCII）の文字なら true を返す
bool IsHankaku(char32_t c);
void WriteUnicode(PixelWriter& writer, Vector2D<int> pos, char32_t c, const PixelColor& color);
