#include "asteria/ascii_numput.hpp"
#include "benchmark.h"

static register_method _("asteria", [](double value, char* buffer) -> char* {
  asteria::ascii_numput p;
  p.put_DD(value);
  size_t size = p.size();
  memcpy(buffer, p.data(), 32);
  return buffer + size;
});
