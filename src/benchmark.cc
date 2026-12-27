// A rewrite of Milo Yip's dtoa-benchmark.
// Copyright (c) 2025 - present, Victor Zverovich
// Distributed under the MIT license.

#include "benchmark.h"

#include <benchmark/benchmark.h>
#include <math.h>    // isnan, isinf
#include <stdint.h>  // uint64_t
#include <stdio.h>   // rename, snprintf
#include <string.h>  // memcpy, strcmp, strlen

#include <algorithm>  // std::sort
#include <cmath>      // std::abs
#include <exception>
#include <fstream>
#include <iterator>  // std::istreambuf_iterator
#include <limits>
#include <random>  // std::mt19937_64
#include <string>
#include <string_view>
#include <utility>  // std::swap
#include <vector>

#include "double-conversion/double-conversion.h"
#include "fmt/format.h"

namespace {

constexpr int max_digits = std::numeric_limits<double>::max_digits10;
constexpr int num_doubles_per_digit = 100'000;
constexpr size_t num_random_doubles = 100'000;
constexpr size_t num_canada_coordinates = 111'126;

struct method {
  std::string name;
  dtoa_fun dtoa;
};

std::vector<method> methods;

#ifndef MACHINE
#  define MACHINE "unknown"
#endif

#ifndef CANADA_JSON
#  define CANADA_JSON "data/canada.json"
#endif

auto os_name() -> const char* {
#if defined(__linux__)
  return "linux";
#elif defined(__APPLE__)
  return "macos";
#elif defined(_WIN32)
  return "windows";
#endif
  return "unknown";
}

#define DO_STRINGIFY(x) #x
#define STRINGIFY(x) DO_STRINGIFY(x)

auto compiler_name() -> const char* {
#if defined(__clang__)
  return "clang" STRINGIFY(__clang_major__) "." STRINGIFY(__clang_minor__);
#elif defined(__GNUC__)
  return "gcc" STRINGIFY(__GNUC__) "." STRINGIFY(__GNUC_MINOR__);
#elif defined(_MSC_VER)
  return "msvc";
#endif
  return "unknown";
}

struct from_chars_result {
  double value;
  size_t count;
};

auto from_chars(const char* buffer, size_t size) -> from_chars_result {
  using namespace double_conversion;
  StringToDoubleConverter converter(
      StringToDoubleConverter::ALLOW_TRAILING_JUNK, 0.0, 0.0, NULL, NULL);
  int count = 0;
  double value = converter.StringToDouble(buffer, int(size), &count);
  return {value, size_t(count)};
}

// Random number generator from the original dtoa-benchmark.
class rng {
 private:
  unsigned seed_;

  auto next() -> unsigned {
    seed_ = 214013 * seed_ + 2531011;
    return seed_;
  }

 public:
  explicit rng(unsigned seed = 0) : seed_(seed) {}

  auto operator()() -> double {
    uint64_t bits = 0;
    bits = uint64_t(next()) << 32;
    bits |= next();  // Must be a separate statement to prevent reordering.
    double d = 0;
    memcpy(&d, &bits, sizeof(d));
    return d;
  }
};

void verify(const method& m) {
  if (m.name == "null") return;

  fmt::print("Verifying {:20} ... ", m.name);

  bool first = true;
  auto verify_value = [&](double value, dtoa_fun dtoa, const char* expected) {
    char buffer[1024] = {};
    *dtoa(value, buffer) = '\0';

    if (expected && strcmp(buffer, expected) != 0) {
      if (first) {
        fmt::print("\n");
        first = false;
      }
      fmt::print("warning: expected {} but got {}\n", expected, buffer);
    }

    size_t len = strlen(buffer);
    auto [roundtrip, count] = from_chars(buffer, len);
    if (len != count) {
      fmt::print("error: some extra character {} -> '{}'\n", value, buffer);
      throw std::exception();
    }
    if (value != roundtrip) {
      fmt::print("error: roundtrip fail {} -> '{}' -> {}\n", value, buffer,
                 roundtrip);
      throw std::exception();
    }
    return len;
  };

  // Verify boundary and simple cases.
  // This gives benign errors in ostringstream and sprintf:
  // Error: expect 0.1 but actual 0.10000000000000001
  // Error: expect 1.2345 but actual 1.2344999999999999
  struct test_case {
    double value;
    const char* expected;
  };
  const test_case cases[] =  //
      {{0},
       {0.1, "0.1"},
       {0.12, "0.12"},
       {0.123, "0.123"},
       {0.1234, "0.1234"},
       {1.2345, "1.2345"},
       {1.0 / 3.0},
       {2.0 / 3.0},
       {10.0 / 3.0},
       {20.0 / 3.0},
       {std::numeric_limits<double>::min()},
       {std::numeric_limits<double>::max()},
       {std::numeric_limits<double>::denorm_min()}};
  for (auto c : cases) verify_value(c.value, m.dtoa, c.expected);

  rng r;
  size_t total_len = 0;
  size_t max_len = 0;
  constexpr int num_random_cases = 100'000;
  for (int i = 0; i < num_random_cases; ++i) {
    double d = 0;
    do {
      d = r();
    } while (isnan(d) || isinf(d));
    size_t len = verify_value(d, m.dtoa, nullptr);
    total_len += len;
    if (len > max_len) max_len = len;
  }

  double avg_len = double(total_len) / num_random_cases;
  fmt::print("OK. Length Avg = {:2.3f}, Max = {}\n", avg_len, max_len);
}

auto get_random_digit_data(int digit) -> const double* {
  static const std::vector<double> random_digit_data = []() {
    std::vector<double> data;
    data.reserve(num_doubles_per_digit * max_digits);
    rng r;
    for (int digit = 1; digit <= max_digits; ++digit) {
      for (size_t i = 0; i < num_doubles_per_digit; ++i) {
        double d = 0;
        do {
          d = r();
          if (isnan(d) || isinf(d)) continue;

          // Limit the number of digits. This can round up to infinity.
          char buffer[64];
          int len = snprintf(buffer, sizeof(buffer), "%.*g", digit, d);
          d = from_chars(buffer, size_t(len)).value;
        } while (isnan(d) || isinf(d));
        data.push_back(d);
      }
    }
    return data;
  }();
  return random_digit_data.data() + (digit - 1) * num_doubles_per_digit;
}

auto get_mixed_pool() -> const std::vector<double>& {
  static const std::vector<double> pool = [] {
    std::vector<double> v;
    v.reserve(num_doubles_per_digit * max_digits);
    for (int d = 1; d <= max_digits; ++d) {
      const double* p = get_random_digit_data(d);
      v.insert(v.end(), p, p + num_doubles_per_digit);
    }
    // Not std::shuffle: its algorithm is implementation-defined, so libstdc++,
    // libc++ and MSVC produce different orders from the same generator.
    std::mt19937_64 gen;
    for (size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[gen() % i]);
    return v;
  }();
  return pool;
}

// Uniformly distributed finite bit patterns of both signs. std::mt19937_64 is
// used directly because its output, unlike that of distributions and
// std::shuffle, is fully specified by the standard and identical everywhere.
auto get_random_pool() -> const std::vector<double>& {
  static const std::vector<double> pool = [] {
    std::vector<double> v;
    v.reserve(num_random_doubles);
    std::mt19937_64 gen;
    while (v.size() < num_random_doubles) {
      uint64_t bits = gen();
      if (((bits >> 52) & 0x7ff) == 0x7ff) continue;  // Skip inf and NaN.
      double d = 0;
      memcpy(&d, &bits, sizeof(d));
      v.push_back(d);
    }
    return v;
  }();
  return pool;
}

// All coordinates from canada.json in file order, including duplicates.
auto get_canada_pool() -> const std::vector<double>& {
  static const std::vector<double> pool = [] {
    std::ifstream in(CANADA_JSON, std::ios::binary);
    if (!in) {
      fmt::print("error: cannot open {}\n", CANADA_JSON);
      throw std::exception();
    }
    std::string json{std::istreambuf_iterator<char>(in), {}};
    std::vector<double> v;
    v.reserve(num_canada_coordinates);
    for (size_t i = 0; i < json.size(); ++i) {
      char c = json[i];
      if (c == '"') {
        i = json.find('"', i + 1);
        if (i == std::string::npos) break;
      } else if (c == '-' || (c >= '0' && c <= '9')) {
        auto [value, count] = from_chars(json.data() + i, json.size() - i);
        if (count == 0) break;
        v.push_back(value);
        i += count - 1;
      }
    }
    if (v.size() != num_canada_coordinates) {
      fmt::print("error: expected {} numbers in {} but got {}\n",
                 num_canada_coordinates, CANADA_JSON, v.size());
      throw std::exception();
    }
    return v;
  }();
  return pool;
}

void run_random_digit(benchmark::State& state, dtoa_fun dtoa, int digit) {
  const double* data = get_random_digit_data(digit);
  char buffer[256];
  for (auto _ : state) {
    for (int i = 0; i < num_doubles_per_digit; ++i) {
      char* end = dtoa(data[i], buffer);
      benchmark::DoNotOptimize(end);
      benchmark::ClobberMemory();
    }
  }
  state.counters["Throughput"] = benchmark::Counter(
      double(num_doubles_per_digit), benchmark::Counter::kIsIterationInvariantRate);
  state.counters["Time/double"] = benchmark::Counter(
      double(num_doubles_per_digit), benchmark::Counter::kIsIterationInvariantRate |
                                 benchmark::Counter::kInvert);
}

using pool_fun = auto (*)() -> const std::vector<double>&;

void run_pool(benchmark::State& state, dtoa_fun dtoa, pool_fun get_pool) {
  const auto& pool = get_pool();
  char buffer[256];
  for (auto _ : state) {
    for (double x : pool) {
      char* end = dtoa(x, buffer);
      benchmark::DoNotOptimize(end);
      benchmark::ClobberMemory();
    }
  }
  state.counters["Throughput"] = benchmark::Counter(
      double(pool.size()), benchmark::Counter::kIsIterationInvariantRate);
  state.counters["Time/double"] = benchmark::Counter(
      double(pool.size()), benchmark::Counter::kIsIterationInvariantRate |
                               benchmark::Counter::kInvert);
}

void register_all(bool per_digit, bool random, bool canada) {
  if (canada) get_canada_pool();  // Fail before running any benchmarks.
  for (const auto& m : methods) {
    if (per_digit) {
      for (int d = 1; d <= max_digits; ++d) {
        std::string name = m.name + "/d" + std::to_string(d);
        benchmark::RegisterBenchmark(name.c_str(), run_random_digit, m.dtoa, d);
      }
    }
    benchmark::RegisterBenchmark(m.name.c_str(), run_pool, m.dtoa,
                                 get_mixed_pool);
    if (random) {
      benchmark::RegisterBenchmark((m.name + "/random").c_str(), run_pool,
                                   m.dtoa, get_random_pool);
    }
    if (canada) {
      benchmark::RegisterBenchmark((m.name + "/canada").c_str(), run_pool,
                                   m.dtoa, get_canada_pool);
    }
  }
}

// Formats a counter value with 2 fractional digits, applying SI auto-scaling
// so the mantissa always sits in [1, 1000) (or in [0.01, 1) for tiny values).
auto format_counter(double n) -> std::string {
  static const char* const big[] = {"k", "M", "G", "T", "P", "E", "Z", "Y"};
  static const char* const small[] = {"m", "u", "n", "p", "f", "a", "z", "y"};
  double v = n;
  const char* prefix = "";
  double a = std::abs(v);
  if (a > 999) {
    for (int i = 0; i < 8 && std::abs(v) > 999; ++i) {
      v /= 1000;
      prefix = big[i];
    }
  } else if (a > 0 && a < 0.01) {
    for (int i = 0; i < 8 && std::abs(v) < 1.0; ++i) {
      v *= 1000;
      prefix = small[i];
    }
  }
  return fmt::format("{:.2f}{}", v, prefix);
}

// Console reporter that formats counter cells with 2 fractional digits while
// reusing google benchmark's tabular column layout for everything else.
class pretty_reporter : public benchmark::ConsoleReporter {
 public:
  pretty_reporter() : benchmark::ConsoleReporter(OO_Tabular) {}

 protected:
  void PrintRunData(const Run& report) override {
    Run copy = report;
    std::string cells;
    for (const auto& kv : copy.counters) {
      const auto& c = kv.second;
      const char* unit = "";
      if (c.flags & benchmark::Counter::kIsRate)
        unit = (c.flags & benchmark::Counter::kInvert) ? "s" : "/s";
      auto cell = format_counter(c.value) + unit;
      std::size_t w = std::max<std::size_t>(10, kv.first.length());
      if (!cells.empty()) cells += ' ';
      cells += fmt::format("{:>{}}", cell, w);
    }
    if (!copy.report_label.empty()) {
      if (!cells.empty()) cells += ' ';
      cells += copy.report_label;
    }
    copy.counters.clear();
    copy.report_label = std::move(cells);
    benchmark::ConsoleReporter::PrintRunData(copy);
  }
};

// 64-bit FNV-1a over the binary64 bit patterns in order, each hashed in
// little-endian byte order regardless of the host.
auto checksum(const std::vector<double>& data) -> std::string {
  uint64_t hash = 0xcbf29ce484222325;
  for (double d : data) {
    uint64_t bits = 0;
    memcpy(&bits, &d, sizeof(d));
    for (int i = 0; i < 8; ++i) {
      hash ^= (bits >> (i * 8)) & 0xff;
      hash *= 0x100000001b3;
    }
  }
  return fmt::format("{:016x}", hash);
}

// JSON reporter that adds checksums of the enabled datasets to the context.
// Google Benchmark reports the console context first, so the checksums only
// appear in the JSON output.
class checksum_json_reporter : public benchmark::JSONReporter {
 public:
  checksum_json_reporter(bool random, bool canada)
      : random_(random), canada_(canada) {}

  auto ReportContext(const Context& context) -> bool override {
    benchmark::AddCustomContext("mixed_checksum", checksum(get_mixed_pool()));
    if (random_)
      benchmark::AddCustomContext("random_checksum",
                                  checksum(get_random_pool()));
    if (canada_)
      benchmark::AddCustomContext("canada_checksum",
                                  checksum(get_canada_pool()));
    return JSONReporter::ReportContext(context);
  }

 private:
  bool random_;
  bool canada_;
};

}  // namespace

register_method::register_method(const char* name, dtoa_fun dtoa) {
  methods.push_back(method{name, dtoa});
}

auto main(int argc, char** argv) -> int {
  bool per_digit = true;
  bool random = false;
  bool canada = false;
  std::string commit_hash;
  std::string json_out;
  int out = 1;
  for (int i = 1; i < argc; ++i) {
    auto arg = std::string_view(argv[i]);
    if (arg == "--per-digit") {
      per_digit = true;
    } else if (arg == "--no-per-digit") {
      per_digit = false;
    } else if (arg == "--random") {
      random = true;
    } else if (arg == "--canada") {
      canada = true;
    } else if (arg.substr(0, 14) == "--commit-hash=") {
      commit_hash = std::string(arg.substr(14));
    } else if (arg.substr(0, 11) == "--json-out=") {
      json_out = std::string(arg.substr(11));
    } else {
      argv[out++] = argv[i];
    }
  }
  argc = out;

  std::sort(
      methods.begin(), methods.end(),
      [](const method& lhs, const method& rhs) { return lhs.name < rhs.name; });

  for (const method& m : methods) verify(m);

  // Default output path matches the layout consumed by generate-html.py:
  // results/<machine>_<os>_<compiler>_<commit>.json
  if (json_out.empty() && per_digit) {
    std::string suffix = commit_hash.empty() ? "" : "_" + commit_hash;
    json_out = fmt::format("results/{}_{}_{}{}.json", MACHINE, os_name(),
                           compiler_name(), suffix);
  }

  register_all(per_digit, random, canada);

  // Google Benchmark opens --benchmark_out itself, creating the file before
  // any benchmark runs, and aborts on fatal errors. Write to a temporary file
  // and rename it on success so a failed run never leaves a truncated
  // results/*.json for generate-html.py to read.
  std::string json_tmp = json_out + ".tmp";
  std::vector<char*> extra_argv(argv, argv + argc);
  std::string benchmark_out_arg;
  if (!json_out.empty()) {
    benchmark_out_arg = "--benchmark_out=" + json_tmp;
    extra_argv.push_back(benchmark_out_arg.data());
  }
  int extra_argc = static_cast<int>(extra_argv.size());
  benchmark::Initialize(&extra_argc, extra_argv.data());
  if (benchmark::ReportUnrecognizedArguments(extra_argc, extra_argv.data()))
    return 1;

  // Stash provenance in the JSON `context` block. This is in addition to the
  // information already encoded in the file name so consumers don't have to
  // parse the path.
  benchmark::AddCustomContext("machine", MACHINE);
  benchmark::AddCustomContext("os", os_name());
  benchmark::AddCustomContext("compiler", compiler_name());
  if (!commit_hash.empty())
    benchmark::AddCustomContext("commit_hash", commit_hash);

  pretty_reporter console;
  checksum_json_reporter json_rep(random, canada);
  if (json_out.empty())
    benchmark::RunSpecifiedBenchmarks(&console);
  else
    benchmark::RunSpecifiedBenchmarks(&console, &json_rep);
  benchmark::Shutdown();

  if (!json_out.empty() && rename(json_tmp.c_str(), json_out.c_str()) != 0) {
    fmt::print("error: cannot rename '{}' to '{}'\n", json_tmp, json_out);
    return 1;
  }
  return 0;
}
