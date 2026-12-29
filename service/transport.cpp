#include "transport.h"
#include "network.h"
#include <boost/asio.hpp>
#include <boost/asio/experimental/awaitable_operators.hpp>
#include <boost/asio/ssl.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <map>
#include <set>
#include <thread>

namespace chubby {
  namespace {
    namespace net = boost::asio;
    namespace ssl = net::ssl;
    using net::ip::address_v4;
    using net::ip::tcp;
    using net::ip::udp;
    using net::awaitable;
    using net::use_awaitable;
    using namespace std::chrono_literals;
    using Stream = ssl::stream<tcp::socket>;
    using Clock = std::chrono::steady_clock;
    using Error = boost::system::error_code;
    constexpr size_t max_frame = 4 * 1024 * 1024;
    constexpr std::string_view marker = "CHUBBYLIGHT/2";
    constexpr unsigned char protocol[] = "\x12" "chubbylight-hive/2";
    static_assert(protocol[0] == sizeof(protocol) - 2);

    void configure(SSL_CTX *ctx, EVP_PKEY *key) {
      auto cert = certificate(key);
      require(SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) == 1 &&
              SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION) == 1 &&
              SSL_CTX_use_certificate(ctx, cert.get()) == 1 && SSL_CTX_use_PrivateKey(ctx, key) == 1 &&
              SSL_CTX_check_private_key(ctx) == 1 && SSL_CTX_set_num_tickets(ctx, 0) == 1 &&
              SSL_CTX_set_alpn_protos(ctx, protocol, sizeof(protocol) - 1) == 0);
      SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
      SSL_CTX_set_alpn_select_cb(ctx, [](SSL *, const unsigned char **out, unsigned char *len,
                                         const unsigned char *in, unsigned size, void *) {
        if (size != sizeof(protocol) - 1 || std::memcmp(in, protocol, size)) return SSL_TLSEXT_ERR_ALERT_FATAL;
        *out = protocol + 1;
        *len = protocol[0];
        return SSL_TLSEXT_ERR_OK;
      }, nullptr);
      // TLS proves possession. The pinned key or the household handler decides membership.
      SSL_CTX_set_verify_depth(ctx, 0);
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
        [](int valid, X509_STORE_CTX *chain) -> int {
          return valid || X509_STORE_CTX_get_error(chain) == X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT;
        });
    }

    EVP_PKEY *peer(Stream &stream) {
      auto tls = stream.native_handle();
      const unsigned char *selected = nullptr;
      unsigned length = 0;
      SSL_get0_alpn_selected(tls, &selected, &length);
      require(length == protocol[0] && std::memcmp(selected, protocol + 1, length) == 0);
      auto cert = SSL_get0_peer_certificate(tls);
      require(cert && X509_cmp_current_time(X509_get0_notBefore(cert)) < 0 &&
              X509_cmp_current_time(X509_get0_notAfter(cert)) > 0);
      return X509_get0_pubkey(cert);
    }

    auto until(Clock::time_point deadline) {
      require(Clock::now() < deadline);
      return net::cancel_at(deadline, use_awaitable);
    }

    awaitable<void> send(Stream &stream, const Json &value, Clock::time_point deadline) {
      auto bytes = value.dump();
      require(value.is_object() && bytes.size() <= max_frame);
      const auto size = htonl(static_cast<uint32_t>(bytes.size()));
      const std::array<net::const_buffer, 2> frame{net::buffer(&size, sizeof(size)), net::buffer(bytes)};
      co_await net::async_write(stream, frame, until(deadline));
    }

    awaitable<Json> receive(Stream &stream, Clock::time_point deadline) {
      uint32_t size = 0;
      co_await net::async_read(stream, net::buffer(&size, sizeof(size)), until(deadline));
      size = ntohl(size);
      require(size && size <= max_frame);
      std::string bytes(size, '\0');
      co_await net::async_read(stream, net::buffer(bytes), until(deadline));
      co_return parse_record(bytes);
    }

    // The program behind an answer has its end of the pipe in a moment.
    awaitable<bool> connected(HANDLE pipe, Clock::time_point deadline) {
      net::windows::object_handle event(co_await net::this_coro::executor, CreateEventW(nullptr, TRUE, FALSE, nullptr));
      OVERLAPPED io{};
      io.hEvent = event.native_handle();
      if (ConnectNamedPipe(pipe, &io) || GetLastError() == ERROR_PIPE_CONNECTED) co_return true;
      if (GetLastError() != ERROR_IO_PENDING) co_return false;
      Error late;
      co_await event.async_wait(net::cancel_at(deadline, net::redirect_error(use_awaitable, late)));
      if (late) CancelIoEx(pipe, &io);
      DWORD count = 0;
      co_return GetOverlappedResult(pipe, &io, &count, TRUE);
    }

    // Until the source has ended. Someone who takes nothing any more may still have something to say, so that only ends this
    // direction once the other one has ended too.
    template<class From, class To>
    awaitable<void> pour(From &from, To &to) {
      std::array<char, 65536> bytes;
      for (Error end;;) {
        const auto count = co_await from.async_read_some(net::buffer(bytes), net::redirect_error(use_awaitable, end));
        if (end) co_return;
        co_await net::async_write(to, net::buffer(bytes, count), net::redirect_error(use_awaitable, end));
        if (!end) continue;
        net::steady_timer rest(co_await net::this_coro::executor, 5s);
        co_await rest.async_wait(net::redirect_error(use_awaitable, end));
        co_return;
      }
    }

    // Until one end closes. What that one wrote before still arrives. A PC that vanished is noticed after 20 seconds.
    awaitable<void> join(Stream &stream, LocalHandle end) {
      net::windows::stream_handle pipe(co_await net::this_coro::executor, end.release());
      const auto socket = stream.next_layer().native_handle();
      for (const auto &[level, option, value] : {std::tuple{SOL_SOCKET,SO_KEEPALIVE,1}, std::tuple{int(IPPROTO_TCP),TCP_KEEPIDLE,10},
                                                 std::tuple{int(IPPROTO_TCP),TCP_KEEPINTVL,2}, std::tuple{int(IPPROTO_TCP),TCP_KEEPCNT,5}})
        require(setsockopt(socket, level, option, reinterpret_cast<const char *>(&value), sizeof(value)) == 0);
      using namespace net::experimental::awaitable_operators;
      co_await (pour(stream, pipe) || pour(pipe, stream));
      co_await stream.async_shutdown(until(Clock::now() + 2s));
    }
  }

  struct Transport::Impl {
    const address_v4 local;  // All networks, or loopback in a test, which then has only itself to talk to.
    Handler handle;
    std::string id;
    ssl::context tls{ssl::context::tls};
    // These outlive what still runs in "io". One PC alone never takes all channels.
    unsigned active = 0, channels = 0;
    std::map<std::string, unsigned> held;
    net::io_context io;
    tcp::acceptor listener{io};
    uint16_t port = 0;
    udp::socket queries{io};
    std::jthread worker;

    Impl(EVP_PKEY *key, const std::string &address, uint16_t listenPort, uint16_t discoveryPort, Handler fn):
      local(net::ip::make_address_v4(address)), handle(std::move(fn)), id(device_id(key)) {
      configure(tls.native_handle(), key);
      if (!handle) return;
      listener = tcp::acceptor(io, tcp::endpoint(local, listenPort), false);
      port = listener.local_endpoint().port();
      if (discoveryPort) {
        queries = udp::socket(io, udp::endpoint(local, discoveryPort));
        net::co_spawn(io, advertise(), net::detached);
      }
      net::co_spawn(io, listen(), net::detached);
      worker = std::jthread([this] { io.run(); });
    }

    bool welcome(address_v4 remote, address_v4 here = {}) const {
      return local.is_loopback() ? remote.is_loopback() : may_call(remote.to_uint(), here.to_uint());
    }

    bool nearby(address_v4 remote) const {
      return local.is_loopback() ? remote.is_loopback() :
        std::ranges::any_of(local_networks(), [&](const auto &network) { return network.holds(remote.to_uint()); });
    }

    awaitable<void> listen() {
      for (;;) {
        Error error;
        auto socket = co_await listener.async_accept(net::redirect_error(use_awaitable, error));
        if (error || active >= 16) continue;
        const auto remote = socket.remote_endpoint(error);
        if (error) continue;
        const auto here = socket.local_endpoint(error);
        if (error || !welcome(remote.address().to_v4(), here.address().to_v4())) continue;
        socket.set_option(tcp::no_delay(true), error);
        ++active;
        net::co_spawn(io, serve(std::move(socket)), [this](std::exception_ptr) { --active; });
      }
    }

    awaitable<void> serve(tcp::socket socket) {
      const auto deadline = Clock::now() + 5s;
      Stream stream(std::move(socket), tls);
      co_await stream.async_handshake(ssl::stream_base::server, until(deadline));
      auto key = peer(stream);
      const auto caller = device_id(key);
      auto request = co_await receive(stream, deadline);
      require(Clock::now() < deadline);
      auto [response, pipe] = handle(key, request);
      bool activity = request.value("op", "") == "activity" && response.value("ok", false);
      // Taken before anything waits, or several at once would get more than there are.
      struct Place {
        Impl &all;
        const std::string &caller;
        bool taken = false;
        bool take() {
          constexpr unsigned most = 64, each = 24;
          const auto mine = all.held.find(caller);
          if (all.channels >= most || (mine != all.held.end() && mine->second >= each)) return false;
          ++all.channels;
          ++all.held[caller];
          return taken = true;
        }
        ~Place() {
          if (!taken) return;
          --all.channels;
          if (!--all.held[caller]) all.held.erase(caller);
        }
      } place{*this, caller};
      if ((pipe || activity) && (!place.take() || (pipe && !co_await connected(pipe.get(), deadline)))) {
        pipe.reset();
        activity = false;
        response = {{"ok",false}};
      }
      co_await send(stream, response, deadline);
      if (!pipe && !activity) {
        co_await stream.async_shutdown(until(deadline));
        co_return;
      }
      // Open channels never keep the short requests of streams out.
      const struct Count {
        unsigned &active;
        ~Count() { ++active; }
      } count{--active};
      if (!activity) {
        co_await join(stream, std::move(pipe));
        co_return;
      }
      // Track the remote pointer without a new handshake per frame. Recheck the lease before each update.
      net::steady_timer timer(co_await net::this_coro::executor);
      auto sent = Clock::now();
      for (;;) {
        timer.expires_after(response.contains("at") ? 40ms : 120ms);
        co_await timer.async_wait(use_awaitable);
        auto now = handle(key, request).message;
        if (!now.value("ok", false)) co_return;
        if (response == now && Clock::now() - sent < 750ms) continue;
        response = std::move(now);
        co_await send(stream, response, Clock::now() + 2s);
        sent = Clock::now();
      }
    }

    // A connection to exactly this PC. The caller has sent its request and got the answer.
    awaitable<Json> ask(Stream &stream, const Endpoint &to, const std::string &expected, const Json &body, Clock::time_point deadline) {
      const auto address = net::ip::make_address_v4(to.address);
      // One that was named may be in another network of the house, but never on the internet.
      require((nearby(address) || (to.told && !local.is_loopback() && is_private(address.to_uint()))) && to.port && valid_id(expected));
      auto &socket = stream.next_layer();
      co_await socket.async_connect({address, to.port}, until(deadline));
      // A message is small and leaves in two parts. Windows would hold back the second until the first is confirmed, for up to 0.2 seconds.
      socket.set_option(tcp::no_delay(true));
      co_await stream.async_handshake(ssl::stream_base::client, until(deadline));
      require(device_id(peer(stream)) == expected);
      co_await send(stream, body, deadline);
      co_return co_await receive(stream, deadline);
    }

    awaitable<Json> exchange(const Endpoint &to, const std::string &expected, const Json &body) {
      const auto deadline = Clock::now() + 5s;
      Stream stream(co_await net::this_coro::executor, tls);
      auto reply = co_await ask(stream, to, expected, body, deadline);
      co_await stream.async_shutdown(until(deadline));
      co_return reply;
    }

    awaitable<void> follow(const Endpoint &to, const Json &body, const std::function<void(const Json &)> &update) {
      Stream stream(co_await net::this_coro::executor, tls);
      auto reply = co_await ask(stream, to, to.id, body, Clock::now() + 5s);
      while (reply.value("ok", false)) {
        update(reply);
        reply = co_await receive(stream, Clock::now() + 3s);
      }
    }

    awaitable<void> pass_on(const Endpoint &to, const std::string &expected, const Json &body, LocalHandle pipe) {
      Stream stream(co_await net::this_coro::executor, tls);
      Json reply;
      try { reply = co_await ask(stream, to, expected, body, Clock::now() + 5s); }
      catch (const std::exception &) { reply = {{"ok",false},{"reason","unreachable"}}; }
      auto line = reply.dump() + "\n";
      // It fits into the pipe, so nobody waits for a program that doesn't read. A real answer is much shorter.
      if (line.size() > 4096) {
        reply = {{"ok",false},{"reason","unreachable"}};
        line = reply.dump() + "\n";
      }
      OVERLAPPED writing{};
      DWORD count = 0;
      if (!WriteFile(pipe.get(), line.data(), DWORD(line.size()), nullptr, &writing) && GetLastError() != ERROR_IO_PENDING) co_return;
      if (GetOverlappedResult(pipe.get(), &writing, &count, TRUE) && reply.at("ok") == true) co_await join(stream, std::move(pipe));
    }

    awaitable<void> advertise() {
      for (;;) {
        std::array<char, marker.size() + 16> question;
        udp::endpoint source;
        Error error;
        const auto count = co_await queries.async_receive_from(net::buffer(question), source, net::redirect_error(use_awaitable, error));
        if (error == net::error::operation_aborted) co_return;
        if (error || count != question.size() || !std::string_view(question.data(), count).starts_with(marker) || !welcome(source.address().to_v4())) continue;
        std::string answer(question.data() + marker.size(), 16);
        const auto networkPort = htons(port);
        answer.append(reinterpret_cast<const char *>(&networkPort), sizeof(networkPort));
        answer += id;
        co_await queries.async_send_to(net::buffer(answer), source, net::redirect_error(use_awaitable, error));
      }
    }

    awaitable<std::vector<Endpoint>> discover(uint16_t discoveryPort) {
      require(discoveryPort != 0);
      const auto deadline = Clock::now() + 800ms;
      udp::socket socket(co_await net::this_coro::executor, udp::endpoint(local, 0));
      socket.set_option(net::socket_base::broadcast(true));
      socket.set_option(net::ip::unicast::hops(1));
      auto nonce = random_secret().substr(0, 16);
      auto request = std::string(marker) + nonce;
      std::set<address_v4> everyone;
      if (local.is_loopback()) everyone.insert(local);
      else for (const auto &network : local_networks()) everyone.insert(address_v4(network.everyone()));
      for (const auto &target : everyone) {
        Error gone;  // That network has just gone away. The others still count.
        co_await socket.async_send_to(net::buffer(request), {target, discoveryPort}, net::redirect_error(use_awaitable, gone));
      }
      std::vector<Endpoint> found;
      while (found.size() < 64 && Clock::now() < deadline) {
        udp::endpoint from;
        std::array<char, 83> reply;
        Error ec;
        auto count = co_await socket.async_receive_from(net::buffer(reply), from,
          net::cancel_at(deadline, net::redirect_error(use_awaitable, ec)));
        if (ec == net::error::operation_aborted || ec == net::error::connection_reset) break;
        if (ec == net::error::message_size) continue;
        if (ec) throw boost::system::system_error(ec);
        if (count != 82 || !nearby(from.address().to_v4()) || std::memcmp(reply.data(), nonce.data(), 16)) continue;
        uint16_t candidatePort;
        std::memcpy(&candidatePort, reply.data() + 16, 2);
        std::string candidate(reply.data() + 18, 64);
        if (!candidatePort || !valid_id(candidate)) continue;
        Endpoint ep{from.address().to_string(), ntohs(candidatePort), candidate};
        if (std::ranges::none_of(found, [&](const auto &other) {
            return other.address == ep.address && other.port == ep.port;
        })) found.push_back(std::move(ep));
      }
      co_return found;
    }
  };

  Transport::Transport(EVP_PKEY *key, const std::string &address, uint16_t listenPort, uint16_t discoveryPort, Handler handle):
    impl(std::make_unique<Impl>(key, address, listenPort, discoveryPort, std::move(handle))) {}

  Transport::~Transport() { stop_listening(); }

  void Transport::stop_listening() {
    impl->io.stop();
    if (!impl->worker.joinable()) return;
    impl->worker.join();
    Error ignored;
    impl->listener.close(ignored);
    impl->queries.close(ignored);
  }

  uint16_t Transport::port() const { return impl->port; }

  Json Transport::request(const Endpoint &to, const std::string &expectedDeviceId, const Json &body) {
    net::io_context io;
    auto result = net::co_spawn(io, impl->exchange(to, expectedDeviceId, body), net::use_future);
    io.run();
    return result.get();
  }

  void Transport::wake(const std::string &card) {
    require(card.size() == 12);
    std::string number, call(6, '\xff');
    for (size_t i = 0; i < card.size(); i += 2) number += static_cast<char>(std::stoi(card.substr(i, 2), nullptr, 16));
    for (int i = 0; i < 16; ++i) call += number;
    net::io_context io;
    for (const auto &network : local_networks()) {
      if (!is_private(network.address)) continue;
      Error gone;  // That network has just gone away. The others still count.
      udp::socket socket(io, udp::v4());
      socket.set_option(net::socket_base::broadcast(true));
      socket.bind({address_v4(network.address), 0}, gone);
      if (!gone) socket.send_to(net::buffer(call), {address_v4(network.everyone()), 9}, 0, gone);
    }
  }

  void Transport::follow(const Endpoint &to, const Json &body, std::stop_token stop, const std::function<void(const Json &)> &update) {
    net::io_context io;
    const std::stop_callback end(stop, [&] { io.stop(); });
    net::co_spawn(io, impl->follow(to, body, update), net::detached);
    io.run();
  }

  void Transport::pass_on(const Endpoint &to, const std::string &expectedDeviceId, const Json &body, LocalHandle pipe, std::stop_token stop) {
    net::io_context io;
    const std::stop_callback end(stop, [&] { io.stop(); });
    net::co_spawn(io, impl->pass_on(to, expectedDeviceId, body, std::move(pipe)), net::detached);
    io.run();
  }

  std::vector<Endpoint> Transport::discover(uint16_t discoveryPort) {
    net::io_context io;
    auto result = net::co_spawn(io, impl->discover(discoveryPort), net::use_future);
    io.run();
    return result.get();
  }
}
