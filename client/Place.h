#pragma once

#include <SDL.h>

struct HWND__;

// Where the picture of a stream lives on this PC. Moonlight asks here in every stream, and the base answers for an ordinary
// window. A feature may answer instead, for example to put several pictures into one window. It is a library in the folder
// "features" that exports "takePlace". Nothing here may depend on Qt, so the feature doesn't either.
namespace chubby {
struct Place {
    // Shows a finished window. It stays invisible until it has a picture.
    void (*show)(SDL_Window *window);
    // Whether the keyboard belongs to this picture.
    bool (*focused)(SDL_Window *window);
    // Whether the pointer is really here. It may correct where.
    bool (*pointer)(SDL_Window *window, int &x, int &y);
    // Sees every event before Moonlight does. True if nothing is left to do.
    bool (*event)(SDL_Window *window, const SDL_Event &event);
    // A message from the service: what the other PC says about its desktop. It arrives on another thread.
    void (*told)(const char *message);
};

struct Tools {
    Place base;  // The base's own answers.
    void (*conceal)(HWND__ *window);  // Keeps a window invisible until the first picture.
    bool (*captured)();  // The viewer uses the pointer, and sends where it is instead of how far it moved.
    // In a picture of this size. If x, y and the sizes are all negated, it may also lie beyond the picture.
    void (*position)(short x, short y, short width, short height);
    void (*scroll)(short vertical, short horizontal);
    void (*release)();  // Lets go of every key and button.
    void (*fail)();     // Ends the stream because the picture can't be shown.
    bool fullscreen;    // As the user wants it. A feature that shows its own window sets it to false.
};

// Gets the feature's part of the request as JSON. False if it can't be used.
using TakePlace = bool (*)(const char *request, Tools &tools, Place &place);

extern Place place;
}
