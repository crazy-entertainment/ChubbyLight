#pragma once
#include <windows.h>
#include <span>
#include <stdexcept>
#include <vector>

namespace chubby {
  // Only these handles may reach the child. Keep the array and the list alive through CreateProcess.
  class InheritedHandles {
    std::vector<unsigned char> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list;

  public:
    explicit InheritedHandles(std::span<HANDLE> handles) {
      SIZE_T size = 0;
      InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
      storage.resize(size);
      list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
      if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) throw std::runtime_error("Cannot create the child handle list");
      if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), handles.size_bytes(), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(list);
        throw std::runtime_error("Cannot set the child handles");
      }
    }
    InheritedHandles(const InheritedHandles &) = delete;
    InheritedHandles &operator=(const InheritedHandles &) = delete;
    ~InheritedHandles() { DeleteProcThreadAttributeList(list); }
    LPPROC_THREAD_ATTRIBUTE_LIST get() const { return list; }
  };
}
