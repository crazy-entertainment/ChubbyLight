#pragma once
#include "household.h"
#include "local_pipe.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>

namespace chubby {
  struct Endpoint {
    std::string address;
    std::uint16_t port;
    std::string id;
    bool told = false;  // This PC doesn't see it. Another one of the Hive does and has named it, or it is outside.
  };

  // An answer. With a pipe the connection stays open afterwards, and everything passes between the other PC and whoever
  // is at the other end of that pipe.
  struct Reply {
    Json message;
    LocalHandle pipe;
    Reply(Json answer, LocalHandle end = nullptr) : message(std::move(answer)), pipe(std::move(end)) {}
  };

  class Transport {
  public:
    // Called on the listener thread. The key is borrowed for this request only.
    using Handler = std::function<Reply(EVP_PKEY *, const Json &)>;
    // Listens in all networks at "0.0.0.0". Only tests use another address, on loopback. An empty handler is outbound-only.
    // Neither listen port is bound in that case.
    Transport(EVP_PKEY *key, const std::string &address, std::uint16_t listenPort,
              std::uint16_t discoveryPort, Handler handle);
    ~Transport();

    void stop_listening();
    std::uint16_t port() const;
    Json request(const Endpoint &to, const std::string &expectedDeviceId, const Json &body);
    // Same authenticated connection, carrying a sequence of small updates while the stream is open.
    void follow(const Endpoint &to, const Json &body, std::stop_token stop, const std::function<void(const Json &)> &update);
    // The same request from this side. The answer goes into the pipe as a line, and after a yes everything else follows.
    // Returns when either end closes.
    void pass_on(const Endpoint &to, const std::string &expectedDeviceId, const Json &body, LocalHandle pipe, std::stop_token stop);
    // Asks in every network. A PC can answer in several, and anyone can claim to be one, so only a connection tells which answer is
    // right. Only pin IDs from membership or an invitation.
    std::vector<Endpoint> discover(std::uint16_t discoveryPort);
    // Calls the sleeping PC with this network card (see core/network.h) in every network at home. Its card hears that if it is set up for it.
    static void wake(const std::string &card);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
  };
}
