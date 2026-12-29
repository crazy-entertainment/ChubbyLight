#include "admission.h"
#include "core/admission.h"
#include <Simple-Web-Server/utility.hpp>
extern "C" {
#include <moonlight-common-c/src/Input.h>
}
#include "src/crypto.h"
#include "src/config.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include "core/display_target.h"
#include "core/network.h"
#include "core/windows_session.h"
#include <atomic>
#include "src/globals.h"
#include "src/input.h"
#include "src/process.h"
#include "src/rtsp.h"
#include "src/platform/common.h"
#include "src/utility.h"
#include "src/video.h"
#include <windows.h>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace chubby {
  // As in core/identity.cpp. This must come before Sunshine's own static objects use OpenSSL.
  __attribute__((constructor(101))) static void isolate_openssl() {
    OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);
  }

  namespace {
    std::mutex mutex;
    StreamAdmission admission;
    std::atomic_bool draw_pointer{true};
    std::atomic_bool waiting{false}, changed{false};
    // Blank stands for the main screen. The service names another one before it admits a viewer.
    std::atomic<std::shared_ptr<const CaptureTarget>> target{std::make_shared<const CaptureTarget>()};
    // Whether it is still there. Every frame and every movement of the mouse needs to know, so nobody asks Windows each time.
    std::atomic_bool there{true};

    void look() {
      const auto current = target.load();
      there = !current->output.name[0] || current->active();
    }

    bool read_target(std::string_view hex) {
      auto next = std::make_shared<CaptureTarget>();
      if (hex.size() != 2 * sizeof(*next)) return false;
      const auto bytes = reinterpret_cast<unsigned char *>(next.get());
      for (std::size_t i = 0; i < sizeof(*next); ++i)
        if (std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, bytes[i], 16).ptr != hex.data() + 2 * i + 2) return false;
      target = std::move(next);
      look();
      return true;
    }

    // Only the parent owns the writer. Read at most the bytes already queued,
    // so a partial update cannot block a request or delay shutdown.
    bool drain() {
      static std::string pending;
      const auto input = GetStdHandle(STD_INPUT_HANDLE);
      DWORD available = 0;
      if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) return false;
      if (!available) return true;
      while (available) {
        char buffer[4096];
        DWORD count = 0;
        if (!ReadFile(input, buffer, (std::min)(available, DWORD(sizeof(buffer))), &count, nullptr) || !count) return false;
        available -= count;
        pending.append(buffer, count);
        for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
          const auto line = std::string_view(pending).substr(0, end);
          if (line.starts_with("CT1 ")) {
            if (!read_target(line.substr(4))) return false;
          } else {
            if (line == "END") {
              // Send the existing graceful termination packet before revocation drops the peers.
              if (auto stop = mail::man->event<bool>(mail::broadcast_shutdown)) stop->raise(true);
              admission.finish(GetTickCount64());
            } else if (!admission.replace(line, GetTickCount64())) return false;
            draw_pointer = admission.show_pointer();
            changed = true;
          }
          pending.erase(0, end + 1);
        }
        if (pending.size() > StreamAdmission::max_bytes) return false;
      }
      // A closed writer can leave one final grant buffered in the pipe.
      return PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr) != 0;
    }

    bool refresh() {
      static bool connected = true;
      if (connected) connected = drain();
      waiting = !connected || admission.paused();
      return connected;
    }
  }

  static std::string fingerprint(std::string_view pem) {
    auto cert = crypto::x509(std::string(pem));
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (!cert || !X509_digest(cert.get(), EVP_sha256(), digest, &size) || size != 32) return {};
    return util::hex_vec(digest, digest + size, true);
  }

  static bool admitted(std::string_view id, bool running) {
    std::lock_guard lock(mutex);
    if (id.empty() || !refresh() || !admission.permits(id, GetTickCount64())) return false;
    return running || desktop_available();
  }

  bool may_stream(std::string_view pem, bool running) {
    return admitted(fingerprint(pem), running);
  }

  bool complete(std::string &query) {
    auto fields = SimpleWeb::QueryString::parse(query);
    fields.erase("localAudioPlayMode");
    fields.emplace("localAudioPlayMode", "1");
    // Read it once more: what is checked here must be exactly what Sunshine gets to see.
    fields = SimpleWeb::QueryString::parse(query = SimpleWeb::QueryString::create(fields));
    const auto key = fields.find("rikey"), program = fields.find("appid");
    return (key == fields.end() || (key->second.size() == 32 && key->second.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)) &&
           (program == fields.end() || program->second != "0");
  }

  static HANDLE status{};

  bool stream_started(std::string_view pem) {
    DWORD bytes{};
    const auto id = fingerprint(pem);
    return admitted(id, false) && WriteFile(status, id.data(), 64, &bytes, nullptr) && bytes == 64;
  }

  // See Worker::by_processor in service/worker.h.
  static void report(char what) {
    const std::string message(64, what);
    DWORD bytes = 0;
    WriteFile(status, message.data(), DWORD(message.size()), &bytes, nullptr);
  }
  void encoder_used(std::string_view name) { report(name == "software" ? '1' : '2'); }
  void encoder_wanted(bool processor) { report(processor ? '3' : '4'); }

  bool show_pointer() { return draw_pointer.load(std::memory_order_relaxed); }

  bool forward_input(std::string_view pem, std::string_view input) {
    NV_INPUT_HEADER header{};
    if (input.size() < sizeof(header)) return false;
    std::memcpy(&header, input.data(), sizeof(header));
    const auto kind = util::endian::little(header.magic);
    // LiSendPointerPresence sends a header only. It is neither movement
    // nor shared-control activity and must never reach input injection.
    if (kind == 0x434C5000u || kind == 0x434C5001u) {
      if (input.size() == sizeof(header) && util::endian::big(header.size) == sizeof(header.magic)) {
        const auto id = fingerprint(pem);
        std::lock_guard lock(mutex);
        if (refresh()) {
          admission.pointer_inside(id, kind == 0x434C5001u, GetTickCount64());
          draw_pointer = admission.show_pointer();
        }
      }
      return false;
    }
    const bool typing = kind == KEY_DOWN_EVENT_MAGIC || kind == UTF8_TEXT_EVENT_MAGIC;
    if (!typing && !(kind >= MOUSE_MOVE_ABS_MAGIC && kind <= SCROLL_MAGIC_GEN5) && kind != SS_HSCROLL_MAGIC) return true;
    // Only the source and the kind of activity ever leave this function. Never forward key values or text.
    struct Activity { std::string last; std::chrono::steady_clock::time_point since; };
    static Activity mouse, keyboard;
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto &activity = typing ? keyboard : mouse;
    const auto now = std::chrono::steady_clock::now();
    if (activity.last == pem && now - activity.since < std::chrono::milliseconds(250)) return true;
    auto id = fingerprint(pem);
    if (!admitted(id, true)) return false;
    // The high bits are unused in the 64 ASCII hex digits. Keep stream-start records distinct from input.
    id[typing ? 1 : 0] |= 0x80;
    DWORD bytes{};
    if (WriteFile(status, id.data(), 64, &bytes, nullptr) && bytes == 64) activity = {std::string(pem),now};
    return true;
  }

  static bool read_display_target() {
    DWORD bytes = 0;
    const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
    auto first = std::make_shared<CaptureTarget>();
    if (GetFileType(pipe) != FILE_TYPE_PIPE ||
        !ReadFile(pipe, &status, sizeof(status), &bytes, nullptr) || bytes != sizeof(status) ||
        GetFileType(status) != FILE_TYPE_PIPE ||
        !ReadFile(pipe, first.get(), sizeof(*first), &bytes, nullptr) || bytes != sizeof(*first) ||
        (first->output.name[0] && !first->active())) return false;
    target = std::move(first);
    return true;
  }

  bool desktop_available() {
    return !waiting && desktop_reachable();
  }

  bool output_active() { return desktop_available() && there; }

  bool selected_display(const wchar_t *name, bool primary) {
    const auto current = target.load();
    if (!current->output.name[0]) return primary;
    return !std::wcscmp(name, current->output.name) && current->active();
  }

  std::mutex serving;

  // Sunshine repeats its encoder test for the first viewer, in case it started before the graphics card was ready. If
  // this one fails, the service starts us again a moment later. Otherwise only a real change of the graphics setup repeats it.
  bool ready_to_capture() {
    platf::needs_encoder_reenumeration();
    return video::probe_encoders() == 0;
  }

  // Ends the streams of everyone who is no longer admitted. False if one hangs.
  static bool end_streams() {
    for (const auto until = GetTickCount64() + 4000; rtsp_stream::session_count() > 0; Sleep(10))
      if (GetTickCount64() > until) return false;
    return true;
  }

  // Nobody is admitted. End every stream at once, leave nothing behind for the next viewer and stay ready.
  static void release() {
    if (!end_streams()) return;
    // A launch that was already running may have added one more.
    const std::lock_guard lock(serving);
    {
      const std::lock_guard pipe(mutex);
      refresh();
      if (!admission.empty()) return;
    }
    if (!end_streams()) return;
    if (!video::active_hevc_mode) {
      // A repeated encoder test failed. A new host starts with a complete list of formats again.
      mail::man->event<bool>(mail::shutdown)->raise(true);
      return;
    }
    proc::proc.terminate();
    display_cursor = true;
    report('0');
  }

  // False once the service is gone.
  static bool monitor(std::stop_token stop) {
    // Consume messages even when no request or active slot is polling.
    for (bool heard = false; !stop.stop_requested(); Sleep(100)) {
      bool connected, current, idle, update;
      {
        std::lock_guard lock(mutex);
        connected = refresh();
        idle = admission.empty();
        current = admission.current(GetTickCount64());
        update = changed.exchange(false) || current != heard;
        heard = current;
      }
      if (!connected) {
        // The service is gone. Tell the viewers instead of leaving them with a frozen picture, then end in any case.
        std::thread([] {
          Sleep(5000);
          TerminateProcess(GetCurrentProcess(), 1);
        }).detach();
        release();
        return false;
      }
      // Sunshine looks for ended sessions twice a second. A viewer that lost access can't wait for that.
      bool streaming = false;
      if (!idle) {
        streaming = rtsp_stream::session_count() > 0;
        look();
        input::poll_input(output_active());
      } else if (update) {
        if (current) release();
        else rtsp_stream::session_count();
      }
      choose_encoder(streaming);
    }
    return true;
  }

  // Sunshine asks before it says anything to a caller. A test has two PCs on this one.
  bool local_peer(std::uintptr_t socket) {
    sockaddr_in from {}, here {};
    int size = sizeof(from), length = sizeof(here);
    if (getpeername(socket, reinterpret_cast<sockaddr *>(&from), &size) || getsockname(socket, reinterpret_cast<sockaddr *>(&here), &length) ||
        from.sin_family != AF_INET) return false;
    const auto address = ntohl(from.sin_addr.s_addr);
    return loopback(config::sunshine.bind_address) ? address >> 24 == 127 : may_call(address, ntohl(here.sin_addr.s_addr));
  }

  static bool configure_worker() {
    config::sunshine.flags.reset();
    config::sunshine.system_tray = false;
    config::sunshine.address_family = "ipv4";
    config::audio.install_steam_drivers = false;
    config::video.dd.configuration_option = config::video_t::dd_t::config_option_e::disabled;
    config::stream.lan_encryption_mode = config::stream.wan_encryption_mode = config::ENCRYPTION_MODE_MANDATORY;
    std::lock_guard lock(mutex);
    return refresh();
  }

  std::optional<std::jthread> follow_service() {
    if (!read_display_target() || !configure_worker()) return {};
    return std::jthread([](std::stop_token stop) {
      if (!monitor(stop)) mail::man->event<bool>(mail::shutdown)->raise(true);
    });
  }
}
