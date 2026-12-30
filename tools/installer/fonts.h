// fonts.h -- the open fonts (SIL OFL, assets/fonts) carried inside the program.
#pragma once
struct ImFont;
enum FontId { FontBody, FontBold, FontHead, FontCount };   // Comic Neue, Comic Neue Bold, Anton
bool Fonts_Load();                       // after ImGui::CreateContext; false: a font is missing from the program
ImFont* Fonts_Get(FontId id);
float Fonts_Size(FontId id, float em);   // ImGui's size (ascent to descent) for a letter size in em pixels
