#include "../../core/admission.h"
#include <cstdio>

int main() {
  using chubby::StreamAdmission;
  const std::string a(64, 'A'), b(64, 'B');
  using namespace std::chrono_literals;
  const auto now = std::chrono::steady_clock::now();
  chubby::InputGate input;
  int resets = 0;
  auto reset = [&] { ++resets; };
  auto accept = [&](bool active) { return input.accept(active, reset); };
  input.poll(false, reset, now);
  input.poll(true, reset, now);
  if (accept(true) || resets) return 1;
  input.start();
  if (!accept(true) || accept(false) || accept(true) || accept(false) || resets != 1) return 1;
  input.cleared();
  input.poll(false, reset, now);
  if (accept(true) || accept(false) || resets != 1) return 1;
  input.poll(true, reset, now);
  if (!accept(true) || accept(false) || resets != 2) return 1;

  input.failed();
  input.poll(false, reset, now);
  if (accept(true) || accept(false) || resets != 2) return 1;
  input.poll(true, reset, now);
  input.poll(true, reset, now + 100ms);
  if (accept(true) || resets != 3) return 1;
  input.failed();
  input.poll(true, reset, now + 999ms);
  if (accept(true) || resets != 3) return 1;
  input.poll(true, reset, now + 1s);
  if (accept(true) || resets != 4) return 1;
  input.cleared();
  if (accept(true) || accept(false)) return 1;
  input.poll(true, reset, now + 1100ms);
  if (!accept(true) || accept(false) || resets != 5) return 1;

  StreamAdmission gate;
  if (gate.permits(a, 100) || !gate.replace("CL1 100 " + a + " " + b, 100) ||
      !gate.permits(a, 150) || !gate.permits(b, 150) || gate.permits(b, 3100) ||
      !gate.replace("CL1 3200 " + b, 3200) || gate.permits(a, 3300) ||
      !gate.permits(b, 3300) || gate.replace("CL1 3300 " + b + " ?", 3300) ||
      gate.permits(b, 3300) || gate.replace("CL1 3400 " + a, 3300) ||
      gate.replace("CL2 3400", 3400) || gate.replace("CL1 3400 " + std::string(64, 'G'), 3400) ||
      !gate.replace("CLW 3400 " + a, 3400) || !gate.paused() || !gate.permits(a, 3401) ||
      gate.permits(b, 3401) || gate.permits(a, 6400) ||
      !gate.replace("CL1 6500", 6500) || gate.paused() || gate.permits(a, 6500)) {
    std::puts("FAIL admission");
    return 1;
  }
  if (!gate.replace("CL1 7000 " + a, 7000)) return 1;
  gate.pointer_inside(b, false, 7000);
  if (!gate.show_pointer()) return 1;
  gate.pointer_inside(a, false, 7000);
  gate.pointer_inside(a, false, 7001);
  if (gate.show_pointer() || !gate.replace("CL1 7100 " + a, 7100) || gate.show_pointer()) return 1;
  if (!gate.replace("CL1 7200 " + a + " " + b, 7200) || !gate.show_pointer()) return 1;
  gate.pointer_inside(b, false, 7200);
  if (gate.show_pointer()) return 1;
  gate.pointer_inside(a, true, 7201);
  if (!gate.show_pointer()) return 1;
  if (!gate.replace("CL1 7300 " + b, 7300) || gate.show_pointer()) return 1;
  if (!gate.replace("CL1 7400", 7400) || !gate.show_pointer()) return 1;
  if (!gate.replace("CL1 7500 " + b, 7500)) return 1;
  gate.pointer_inside(b, false, 10500);
  if (!gate.show_pointer()) return 1;
  if (!gate.replace("CLW 10600 " + a + " " + b, 10600)) return 1;
  gate.pointer_inside(a, false, 10600);
  gate.finish(10601);
  if (!gate.empty() || !gate.current(10601) || gate.paused() || gate.permits(a, 10601) || gate.permits(b, 10601)) return 1;
  if (!gate.replace("CL1 10602 " + a, 10602) || !gate.show_pointer() || !gate.permits(a, 10602)) return 1;
  std::puts("PASS input pauses, pointer visibility per viewer, admission, expiry, revocation and clean restart");
}
