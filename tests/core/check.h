#pragma once
#include <source_location>
#include <stdexcept>
#include <string>

#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

// What has to be refused, whatever the reason it gives.
template<class Func>
void rejected(Func fn, const std::source_location where = std::source_location::current()) {
  try { fn(); }
  catch (const std::exception &) { return; }
  throw std::runtime_error("Accepted what it should refuse, line " + std::to_string(where.line()));
}
