#pragma once

namespace chubby {
  // From which point on it counts. The user can choose others.
  struct EncoderLimits {
    int late = 5;     // Percent of the pictures.
    int others = 30;  // Percent of the encoder. A recording of a game takes less, a render more.
    int wait = 5;     // Seconds until the processor takes over,
    int calm = 10;    // and until the card gets the stream back. Renders often come one after another.
  };

  // A render takes the encoder of the graphics card away from a stream. Then the processor encodes until the card has time again. A lagging game never
  // causes that: it doesn't use the encoder, and it needs the processor itself.
  class EncoderChoice {
  public:
    EncoderChoice(const EncoderLimits &chosen = {}) : limits(chosen) {}

    // One second of a stream.
    struct Second {
      int sent = 0;    // Pictures.
      int fresh = 0;   // Those that show something new.
      int late = 0;    // Of these, the ones that took too long.
      int others = 0;  // How much of the card's encoder other programs use, in percent.
      bool game = false;  // Something in fullscreen.
    };
    // Whether the processor should encode from now on.
    bool update(const Second &now);

  private:
    EncoderLimits limits;
    int short_of_time = 0, quiet = 0, worse = 0, before = 0;
    bool processor = false, useless = false;
  };
}
