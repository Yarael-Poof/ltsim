// Minimal PNG writer (RGBA8, uncompressed deflate blocks). For screenshots only.
#pragma once
#include <string>

// rgba: width*height*4 bytes, top row first. Returns false if the file can't be written.
bool writePng(const std::string& utf8Path, int width, int height, const unsigned char* rgba);
