#include "device.h"
#include <iostream>
#include <windows.h>

namespace chubby {
  namespace fs = std::filesystem;

  static void export_invitation(const fs::path &file, const Json &value) {
    auto text = value.dump();
    auto handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(handle != INVALID_HANDLE_VALUE);
    DWORD count{};
    bool ok = WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) && count == text.size();
    if (!CloseHandle(handle) || !ok) {
      DeleteFileW(file.c_str());
      throw std::runtime_error("Cannot write invitation");
    }
  }

  int run(int argc, wchar_t **argv) {
    require(argc >= 3);
    const auto action = std::wstring_view(argv[1]);
    const auto directory = fs::absolute(argv[2]);
    if ((action == L"draft" && argc == 3) || (action == L"recover" && argc == 4)) {
      require(fs::exists(directory / L"profile.bin"));
      Device node(directory);
      if (action == L"draft") std::cout << node.draft().dump() << std::endl;
      else {
        std::string data;
        require(std::getline(std::cin, data) && data.size() <= 16384);
        export_invitation(argv[3], node.recover(Json::parse(data).at("password").get<std::string>()));
      }
      return 0;
    }
    if ((action == L"prepare" || action == L"prepare-configured") && argc == 4) {
      Device node(directory);
      if (action == L"prepare-configured") {
        // Identify the failing step without returning exceptions containing credentials.
        int stage = 2;
        try {
          std::string data;
          require(std::getline(std::cin, data) && data.size() <= 16384);
          auto options = Json::parse(data);
          require(options.is_object() && options.size() == 4);
          stage = 3;
          auto invitation = node.prepare(options);
          stage = 4;
          export_invitation(argv[3], invitation);
        } catch (const std::exception &) {
          return stage;
        }
      } else export_invitation(argv[3],node.prepare());
      return 0;
    }
    return 1;
  }
}

int wmain(int argc, wchar_t **argv) try {
  return chubby::run(argc,argv);
} catch (const std::exception &) {
  std::fputs("Could not prepare the household.\n",stderr);
  return 1;
}
