#pragma once
#include <windows.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace chubby {
  struct CloseHandleLater {
    void operator()(HANDLE h) const { CloseHandle(h); }
  };
  using LocalHandle = std::unique_ptr<void, CloseHandleLater>;

  // Connects two of our programs on this PC that have different rights. The one with more rights creates it.
  class LocalPipe {
  public:
    // Only lets this Windows user in, whatever session they are in. Closing ends every wait. A name belongs to one pipe,
    // so no other program can take it while that is open. With "several" each caller gets a pipe of its own under the
    // same name. Null if the name is taken.
    static std::unique_ptr<LocalPipe> create(const std::wstring &name, const std::wstring &user, HANDLE closing = nullptr,
                                             bool several = false);
    // Waits for the next caller, and lets it go after it has read everything.
    bool accept(DWORD timeout);
    void release();
    // The caller's end, a single attempt. Null while nobody listens.
    static std::unique_ptr<LocalPipe> connect(const std::wstring &name);
    bool read(std::string &bytes, DWORD timeout = INFINITE);
    // The timeout counts for each part of the bytes, so it means that the other end has stopped reading.
    bool write(std::string_view bytes, DWORD timeout = INFINITE);
    // Ends every wait of other threads, and any later one.
    void stop() { SetEvent(stopped.get()); }
    // Only Windows itself can own a pipe of the real service.
    bool trusted() const;
    // For someone who goes on with it in another way.
    HANDLE get() const { return pipe.get(); }
    LocalHandle take() { return std::move(pipe); }
  private:
    LocalPipe(HANDLE h, HANDLE stop) : pipe(h), closing(stop) {}
    template<class Call> bool finish(DWORD &count, DWORD timeout, Call call);
    LocalHandle pipe, stopped{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE closing;
    std::mutex writing;
  };
}
