// A directory of one test run's own, for the exchange tests. Test-only.
#ifndef GAMUT_EXCHANGE_SCRATCH_DIR_HPP
#define GAMUT_EXCHANGE_SCRATCH_DIR_HPP

#include <cstdio>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>

namespace gamut_test {

// A new directory `<prefix>-<random>` in the working directory, reserved
// atomically: creating a directory fails when the name is taken, so two
// runs never share one and nothing that existed before is touched. It and
// what this run put in it are removed when it goes out of scope.
class ScratchDir {
 public:
  explicit ScratchDir(const std::string& prefix) {
    std::random_device rd;
    for (int attempt = 0; attempt < 64; ++attempt) {
      char tag[17];
      std::snprintf(tag, sizeof tag, "%08x%08x", static_cast<unsigned>(rd()),
                    static_cast<unsigned>(rd()));
      const std::filesystem::path candidate = std::filesystem::absolute(prefix + "-" + tag);
      std::error_code ec;
      if (std::filesystem::create_directory(candidate, ec)) {
        path_ = candidate;
        return;
      }
      if (ec && ec != std::errc::file_exists) {
        throw std::runtime_error("cannot create " + candidate.string() + ": " + ec.message());
      }
    }
    throw std::runtime_error("cannot reserve a directory named " + prefix + "-*");
  }
  ~ScratchDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  ScratchDir(const ScratchDir&) = delete;
  ScratchDir& operator=(const ScratchDir&) = delete;

  const std::filesystem::path& path() const { return path_; }
  std::string file(const std::string& name) const { return (path_ / name).string(); }

 private:
  std::filesystem::path path_;
};

}  // namespace gamut_test

#endif  // GAMUT_EXCHANGE_SCRATCH_DIR_HPP
