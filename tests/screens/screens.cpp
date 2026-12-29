// Everything of the feature that needs no window.
#include "../../features/screens/Screens.cpp"
#include <cstdio>
#include <stdexcept>

#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

static bool at(SDL_Point point, int x, int y) { return point.x == x && point.y == y; }

static void dragging() {
    // Two equal screens side by side, each shown in its own size.
    const Picture left{1, 1920, 1080, {0, 0, 1920, 1080}}, right{2, 1920, 1080, {1920, 0, 3840, 1080}};
    const SDL_Point full{1920, 1080};
    CHECK(at(across(left, {700, 300}, full, left), 700, 300));
    CHECK(at(across(right, {0, 0}, full, left), 1920, 0) && at(across(right, {1919, 1079}, full, left), 3839, 1079));
    CHECK(at(across(left, {100, 50}, full, right), -1820, 50));
    // Beside the picture, the pointer stays at its edge.
    CHECK(at(across(left, {-40, 2000}, full, left), 0, 1079));
    // A tile of another shape has bars around the picture.
    CHECK(at(across(right, {480, 420}, {960, 840}, left), 2880, 540) && at(across(right, {480, 100}, {960, 840}, left), 2880, 0));
    // A smaller picture of a larger, higher screen that begins above the main one. Its own bars are the other PC's.
    const Picture wide{3, 1280, 720, {-3440, -360, 0, 1080}};
    CHECK(at(across(left, {0, 0}, full, wide), 1280, 226));
    CHECK(at(across(wide, {640, 360}, {1280, 720}, left), -1720, 360));
    // A screen that stands upright.
    const Picture tall{4, 1080, 1920, {1920, -400, 3000, 1520}};
    CHECK(at(across(tall, {540, 960}, {1080, 1920}, left), 2460, 560));
}

static void requests() {
    chubby::Tools given{};
    chubby::Place place{};
    const auto ask = [&](bool combined, std::vector<const char *> displays, bool mine = true) {
        pictures.clear();
        own = -1;
        given.fullscreen = true;
        Json request = {{"feature","Multiple screens"},{"combined",combined}};
        for (const auto display : displays)
            request["pictures"].push_back({{"process",mine ? GetCurrentProcessId() : 4},{"width",1280},{"height",720},{"display",display}});
        return takePlace(request.dump().c_str(), given, place);
    };
    CHECK(ask(false, {"a","b"}) && given.fullscreen && place.event && place.told);
    CHECK(ask(true, {"a","a"}) && !given.fullscreen);  // The window around them fills the screen instead.
    CHECK(!ask(false, {"a","a"}) && !ask(true, {"a","b"}) && !ask(false, {"a"}) && !ask(false, {"a","b"}, false));
    CHECK(!ask(false, {"a","b","c","d","e","f","g","h","i"}) && !takePlace("{}", given, place) && !takePlace("no", given, place));

    CHECK(ask(false, {"a","b"}));
    place.told(R"({"areas":[[0,0,1920,1080],[1920,0,3840,1080]]})");
    CHECK(pictures[1].area.left == 1920 && pictures[1].area.bottom == 1080);
    for (const auto message : {"", "[]", R"({"game":true})", R"({"areas":[[1,2,3,4]]})", R"({"areas":[[1,2],[3,4]]})", R"({"areas":["a","b"]})"})
        place.told(message);
    CHECK(pictures[1].area.left == 1920);
}

// Only the first viewer plays the sound. It hears about the others' windows through events that SDL must pass on unchanged.
static void sound() {
    CHECK(own == 1);  // The last request made this program the second viewer.
    CHECK(SDL_Init(SDL_INIT_AUDIO | SDL_INIT_EVENTS) == 0 && std::string_view(SDL_GetCurrentAudioDriver()) == "dummy");
    for (const auto message : {SDL_WINDOWEVENT_FOCUS_LOST, SDL_WINDOWEVENT_FOCUS_GAINED}) {
        push(SDL_WINDOWEVENT, message);
        SDL_Event event{};
        CHECK(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT) == 1 && event.window.event == message);
    }
    SDL_Quit();
}

int main() try {
    dragging();
    requests();
    sound();
    std::puts("PASS a drag reaches the right place on every screen, only a complete request is accepted, only one viewer has sound");
} catch (const std::exception &e) {
    std::puts(e.what());
    return 1;
}
