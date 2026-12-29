#include "download.h"
#include "network.h"
#include <boost/asio.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <thread>

namespace chubby {
  namespace {
    namespace net = boost::asio;
    using net::awaitable;
    using net::use_awaitable;
    using net::ip::tcp;
    using namespace std::chrono_literals;

    // The parts around the name of the PC.
    constexpr std::string_view page[] = {R"(<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<meta http-equiv="refresh" content="1; url=/ChubbyLight.exe"><title>ChubbyLight</title>
<style>body{margin:0;min-height:100vh;display:grid;place-items:center;background:radial-gradient(circle at 50% 0,#2a2250,#101116 62%);color:#f6f5fc;font:17px/1.6 "Segoe UI Variable","Segoe UI",sans-serif}
main{max-width:470px;margin:24px}h1{margin:0 0 6px;font-size:34px;line-height:1.2;letter-spacing:-.9px}p{margin:0 0 26px;color:#b9bbcc}
li{margin:14px 0;padding-left:8px}ol{margin:0 0 26px;padding-left:22px;color:#b9bbcc}b{color:#f6f5fc}a{color:#bbabff}</style>
<main><h1>ChubbyLight is on its way</h1><p>Run the file as soon as it is here.</p><ol><li>If your browser warns about it, choose <b>Keep</b>. Edge hides that behind the <b>⋯</b> beside the file.</li>
<li>If Windows doesn’t know the publisher, choose <b>More info</b>, then <b>Run anyway</b>.</li>
<li>Say yes on <b>)", R"(</b> when this PC shows up there.</li></ol><a href="/ChubbyLight.exe">Download again</a></main></html>)"};

    // A PC can be called anything.
    std::string escaped(const std::string &name) {
      std::string text;
      for (const char c : name) text += c == '<' ? "&lt;" : c == '&' ? "&amp;" : std::string(1, c);
      return text;
    }

    std::string head(std::string_view status, std::uint64_t size, std::string_view more = {}) {
      return "HTTP/1.1 " + std::string(status) + "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Length: " +
             std::to_string(size) + "\r\n" + std::string(more) + "\r\n";
    }

    // Which bytes someone asked for, as "Range: bytes=5-9" or the last ones as "bytes=-5". All of them without that, and none if it makes no sense.
    std::pair<std::uint64_t, std::uint64_t> range(std::string request, std::uint64_t size) {
      std::ranges::transform(request, request.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      constexpr std::string_view mark = "\r\nrange: bytes=";
      const auto start = request.find(mark);
      if (start == request.npos) return {0, size};
      const auto text = std::string_view(request).substr(start + mark.size());
      std::uint64_t first = 0, last = 0;
      const auto end = text.data() + text.size();
      if (text.starts_with('-')) {
        if (std::from_chars(text.data() + 1, end, last).ec != std::errc() || !last) return {};
        last = std::min(last, size);
        return {size - last, last};
      }
      const auto dash = std::from_chars(text.data(), end, first);
      if (dash.ec != std::errc() || dash.ptr == end || *dash.ptr != '-' || first >= size) return {};
      if (std::from_chars(dash.ptr + 1, end, last).ec != std::errc()) last = size - 1;
      return last < first ? std::pair<std::uint64_t, std::uint64_t>{} : std::pair{first, std::min(last, size - 1) - first + 1};
    }

    awaitable<void> serve(tcp::socket socket, const std::filesystem::path &file, const std::string &text) {
      // Someone who doesn't take anything for a while is gone.
      const auto soon = [](auto time) { return net::cancel_after(time, use_awaitable); };
      std::string request;
      co_await net::async_read_until(socket, net::dynamic_buffer(request, 16384), "\r\n\r\n", soon(10s));
      const bool features = request.starts_with("GET /features.exe ");
      if (features || request.starts_with("GET /ChubbyLight.exe ")) {
        const auto path = features ? file.parent_path() / "features.exe" : file;
        std::error_code missing;
        const auto size = std::filesystem::file_size(path, missing);
        const auto [first, count] = missing ? std::pair<std::uint64_t, std::uint64_t>{} : range(request, size);
        if (!count) {
          co_await net::async_write(socket, net::buffer(head(missing ? "404 Not Found" : "416 Range Not Satisfiable", 0)), soon(30s));
          co_return;
        }
        std::ifstream input(path, std::ios::binary);
        input.seekg(std::streamoff(first));
        co_await net::async_write(socket, net::buffer(head(count == size ? "200 OK" : "206 Partial Content", count,
          "Content-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n" + (count == size ? std::string() : "Content-Range: bytes " + std::to_string(first) + "-" +
          std::to_string(first + count - 1) + "/" + std::to_string(size) + "\r\n") + "Content-Disposition: attachment; filename=\"ChubbyLight.exe\"\r\n")), soon(30s));
        std::array<char, 65536> part;
        for (auto left = count; left;) {
          input.read(part.data(), std::streamsize(std::min<std::uint64_t>(left, part.size())));
          const auto read = size_t(input.gcount());
          if (!read) co_return;
          co_await net::async_write(socket, net::buffer(part, read), soon(30s));
          left -= read;
        }
      } else if (request.starts_with("GET / ")) {
        co_await net::async_write(socket, net::buffer(head("200 OK", text.size(), "Content-Type: text/html; charset=utf-8\r\n") + text), soon(30s));
      } else co_await net::async_write(socket, net::buffer(head("404 Not Found", 0)), soon(30s));
      socket.shutdown(tcp::socket::shutdown_both);
    }

    awaitable<void> listen(tcp::acceptor &listener, const std::filesystem::path &file, const std::string &text) {
      for (unsigned active = 0;;) {
        boost::system::error_code error;
        auto socket = co_await listener.async_accept(net::redirect_error(use_awaitable, error));
        if (error || active >= 16) continue;
        const auto remote = socket.remote_endpoint(error);
        // From the networks that may call here. It can come from one of them to the address of this PC in another, so that one address is enough for all.
        if (error || !(remote.address().is_loopback() || may_call(remote.address().to_v4().to_uint()))) continue;
        ++active;
        net::co_spawn(listener.get_executor(), serve(std::move(socket), file, text), [&active](std::exception_ptr) { --active; });
      }
    }
  }

  void offer_download(const std::filesystem::path &file, const std::string &name, const std::string &address, std::uint16_t port,
                      const std::function<void(std::uint16_t)> &ready, const std::function<void()> &wait) {
    net::io_context io;
    tcp::acceptor listener(io);
    const auto at = net::ip::make_address_v4(address);
    // Someone types this. With the usual port of the web the address alone is enough, and a short one is better than ours if another program has it.
    for (const auto number : std::initializer_list<std::uint16_t>{80, 81, 82}) {
      try { listener = tcp::acceptor(io, tcp::endpoint(at, number), false); }
      catch (const boost::system::system_error &) { continue; }
      break;
    }
    if (!listener.is_open()) listener = tcp::acceptor(io, tcp::endpoint(at, port), false);
    const auto text = std::string(page[0]) + escaped(name) + std::string(page[1]);
    net::co_spawn(io, listen(listener, file, text), net::detached);
    std::jthread worker([&] { io.run(); });
    ready(listener.local_endpoint().port());
    wait();
    io.stop();
  }
}
