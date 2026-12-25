#include "asteria/ascii_numput.hpp"
#include "benchmark.h"
#include <string.h>

static register_method _("asteria", [](double value, char* buffer) -> char* {
  asteria::ascii_numput p;
  p.put_DD(value);
  memcpy(buffer, p.data(), p.size() + 1);
  return buffer + p.size();
});
