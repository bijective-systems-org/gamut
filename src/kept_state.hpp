// The file that a writer adds runs to, kept so that a program that is killed, or a disk that
// fills up, leaves the runs before.  HDF5 changes a file in many places, and one that stops in
// between is broken.  This driver lies between HDF5 and the drive.  What HDF5 writes past the
// last whole state goes to the drive at once, where that state knows nothing of it; what it
// writes over the state is held in memory until the next one is complete, and then written in one
// go.  That takes under a millisecond for most studies, in which the file says that it is half written.
#ifndef GAMUT_CORE_KEPT_STATE_HPP
#define GAMUT_CORE_KEPT_STATE_HPP

#include <hdf5.h>

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "file_state.hpp"

namespace gamut_core {
namespace internal {

class KeptState {
 public:
  explicit KeptState(const FileState& made);
  ~KeptState();
  KeptState(const KeptState&) = delete;
  KeptState& operator=(const KeptState&) = delete;
  // Whether this process has the file `f` open through this driver, which HDF5's own does not see.
  static bool has(const FileState& f);
  // Gives a file access list this driver, for the one file that is created with it while
  // `state` is there.  HDF5 holds on to the state as long as the file is open.
  static bool use(hid_t access, const std::shared_ptr<KeptState>& state);

  // HDF5 has written all it has, with the mark of a half written file in it, and then without:
  // between the two calls it changes nothing else.
  void marked();
  bool whole();
  // Whether there is a state to go back to.
  bool any() const { return kept_ > 0; }
  // Whether the disk took the next state in part and not the last one back.
  bool broken() const { return broken_; }
  // What HDF5 writes from here on is lost, and closing the file leaves the last whole state.
  void go_back() { back_ = true; }

  // --- for the driver ---
  using Pages = std::map<std::uint64_t, std::vector<unsigned char>>;
  static constexpr std::uint64_t kPage = 4096;
  FileState made_;
  const long long process_;
  std::uint64_t kept_ = 0;          // bytes of the last whole state; 0 before the first
  Pages marked_, held_, top_;       // pages of the state by their number: with the mark, changed since, and since marked()
  bool marking_ = false, back_ = false, broken_ = false;
  void* under_ = nullptr;           // HDF5's own driver's file
  // Writes what is held, the pages with the mark first and those without it last.
  bool write_held();
};

}  // namespace internal
}  // namespace gamut_core

#endif
