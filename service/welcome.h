#pragma once
#include "transport.h"
#include <chrono>
#include <list>
#include <mutex>

namespace chubby {
  // Someone at this PC adds a device. For a few minutes one device can get the invitation of the Hive. After that everything is as if it had been given
  // the private file: the rules for joining apply. A phone brings the code it has scanned from the screen. A new PC knocks, and someone here says yes.
  class Welcome {
  public:
    static constexpr std::chrono::minutes lasts{10};
    // Returns the code for a phone. There is none for a PC, which has to knock.
    std::string open(Json file, bool phone);
    void close();
    // For someone who isn't a member yet. "peer" is the ID of its key, so a yes is for exactly that one.
    Json answer(const std::string &peer, const Json &request);
    bool decide(const std::string &peer, bool yes);
    // Where the page is that offers the program, and the features of this PC beside it. A new PC learns that together with the yes.
    void serves(std::uint16_t port);
    // "open", "used", "blocked" after too many wrong codes, "over", or nothing.
    std::string state() const;
    // The PCs at the door, with their names.
    Json knocking();

  private:
    using Clock = std::chrono::steady_clock;
    struct Guest {
      std::string peer, name, answer;
      Clock::time_point seen;
    };
    mutable std::mutex mutex;
    Json invitation;
    std::string code, now;
    Clock::time_point until;
    std::list<Guest> guests;
    int tries = 0;
    std::uint16_t page = 0;
  };

  // What a new PC downloads names the PC it comes from, so no other one can answer in its place, and the Hive.
  struct Parcel {
    std::string pc, name, root;
    Json json() const { return {{"welcome",pc},{"name",name},{"root",root}}; }
    static Parcel read(const std::filesystem::path &file);
  };
  enum class Fetched { yes, refused, closed, unreachable };
  // The new PC knocks there until someone decides, and turns that file into the invitation. It knocks with the key it joins with, so the yes is for
  // that one. "Page" becomes the address where that PC offers its features, or stays empty.
  Fetched fetch_invitation(Transport &network, const std::filesystem::path &file, const std::string &name, std::uint16_t search, std::string &page);
}
