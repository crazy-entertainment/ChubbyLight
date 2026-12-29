#pragma once
#include <vector>

struct HWND__;

// A stream on a Windows desktop of its own, next to those the user has. Windows lets a program move its own windows between desktops, but
// not make, close or change one. For that these press the keys a user would.
namespace chubby::desktop {
// A window has this property while it is on a desktop of its own.
constexpr wchar_t away[] = L"ChubbyLight.Desktop";
// Makes a desktop, puts the window there and goes along. If the user has turned to something else meanwhile, or Windows doesn't help, the
// window just stays where it is.
void enter(HWND__ *window);
// Brings the window back to where it came from, and closes its desktop unless something else is there by now. If the user is on another
// desktop, it only goes back to close this one if they asked for the end. Otherwise it stays, empty.
void leave(HWND__ *window, bool wanted);
bool entered();
// To the next desktop, with the Windows and Control keys the user holds down. They stay down until the user lets go of them.
void turn(bool right, const std::vector<unsigned short> &held);
// Puts one of our windows on the desktop of another one.
void follow(HWND__ *window, HWND__ *other);
// Several streams can end at once. Going to another desktop meanwhile would make one of them close the wrong one.
void settle();
}
