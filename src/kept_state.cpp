#include "kept_state.hpp"

#include "h5.hpp"

#include <H5FDdevelop.h>
#include <H5FDsec2.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <set>

namespace gamut_core {
namespace internal {
namespace {

struct Handle {
  H5FD_t pub;        // first, as HDF5 sees only this
  H5FD_t* under;
  std::shared_ptr<KeptState> state;
};
struct Access {
  const std::shared_ptr<KeptState>* state;
};

Handle& of(H5FD_t* f) { return *reinterpret_cast<Handle*>(f); }
const Handle& of(const H5FD_t* f) { return *reinterpret_cast<const Handle*>(f); }

hid_t driver();

// HDF5's own way to the drive, for the file below.
hid_t plain_access() {
  static const hid_t access = [] {
    const hid_t a = H5Pcreate(H5P_FILE_ACCESS);
    H5Pset_fapl_sec2(a);
    return a;
  }();
  return access;
}

H5FD_t* open(const char* name, unsigned flags, hid_t access, haddr_t limit) {
  const void* given = H5Pget_driver_info(access);
  if (given == nullptr) return nullptr;
  H5FD_t* under = H5FDopen(name, flags, plain_access(), limit);
  if (under == nullptr) return nullptr;
  auto* h = new (std::nothrow) Handle();
  if (h == nullptr) {
    H5FDclose(under);
    return nullptr;
  }
  h->under = under;
  h->state = *static_cast<const Access*>(given)->state;
  h->state->under_ = under;
  return &h->pub;
}

herr_t close(H5FD_t* f) {
  Handle& h = of(f);
  KeptState& s = *h.state;
  bool good = true;
  if (s.under_ == h.under) {
    if (s.kept_ > 0) {
      if (s.back_) {
        // The state ends where it did.
        good = H5FDset_eoa(h.under, H5FD_MEM_DEFAULT, s.kept_) >= 0;
      } else {
        good = s.write_held();
      }
      good = H5FDtruncate(h.under, H5P_DEFAULT, true) >= 0 && good;
    }
    s.under_ = nullptr;
  }
  good = H5FDclose(h.under) >= 0 && good;
  delete &h;
  return good ? 0 : -1;
}

int compare(const H5FD_t* a, const H5FD_t* b) { return H5FDcmp(of(a).under, of(b).under); }

herr_t query(const H5FD_t* f, unsigned long* flags) {
  if (f == nullptr) {
    *flags = 0;
    return 0;
  }
  if (H5FDquery(of(f).under, flags) < 0) return -1;
  *flags &= ~static_cast<unsigned long>(H5FD_FEAT_SUPPORTS_SWMR_IO);
  return 0;
}

haddr_t end_of_allocated(const H5FD_t* f, H5FD_mem_t type) { return H5FDget_eoa(of(f).under, type); }
herr_t set_end_of_allocated(H5FD_t* f, H5FD_mem_t type, haddr_t to) { return H5FDset_eoa(of(f).under, type, to); }
haddr_t end_of_file(const H5FD_t* f, H5FD_mem_t type) { return H5FDget_eof(of(f).under, type); }
herr_t handle(H5FD_t* f, hid_t, void** out) { return H5FDget_vfd_handle(of(f).under, plain_access(), out); }

herr_t read(H5FD_t* f, H5FD_mem_t type, hid_t, haddr_t from, size_t n, void* out) {
  Handle& h = of(f);
  if (H5FDread(h.under, type, H5P_DEFAULT, from, n, out) < 0) return -1;
  for (const KeptState::Pages* pages : {&h.state->held_, &h.state->top_}) {
    for (auto p = pages->lower_bound(from / KeptState::kPage); p != pages->end(); ++p) {
      const std::uint64_t at = p->first * KeptState::kPage;
      if (at >= from + n) break;
      const std::uint64_t a = std::max<std::uint64_t>(at, from), b = std::min<std::uint64_t>(at + KeptState::kPage, from + n);
      std::memcpy(static_cast<unsigned char*>(out) + (a - from), p->second.data() + (a - at), static_cast<size_t>(b - a));
    }
  }
  return 0;
}

herr_t write(H5FD_t* f, H5FD_mem_t type, hid_t, haddr_t from, size_t n, const void* data) {
  Handle& h = of(f);
  KeptState& s = *h.state;
  if (s.back_) return 0;
  const auto* bytes = static_cast<const unsigned char*>(data);
  // The page in which the state ends is its last.
  const std::uint64_t past = (s.kept_ + KeptState::kPage - 1) / KeptState::kPage * KeptState::kPage;
  try {
    while (n > 0 && from < past) {
      const std::uint64_t page = from / KeptState::kPage, at = page * KeptState::kPage;
      const std::size_t start = static_cast<std::size_t>(from - at), count = std::min(n, static_cast<std::size_t>(KeptState::kPage) - start);
      KeptState::Pages& pages = s.marking_ ? s.top_ : s.held_;
      auto p = pages.find(page);
      if (p == pages.end()) {
        std::vector<unsigned char> now(KeptState::kPage);
        const haddr_t end = H5FDget_eoa(h.under, type);
        if (count < KeptState::kPage && at < end && read(f, type, H5P_DEFAULT, at, static_cast<size_t>(std::min<std::uint64_t>(KeptState::kPage, end - at)),
                             now.data()) < 0) {
          return -1;
        }
        p = pages.emplace(page, std::move(now)).first;
      }
      std::memcpy(p->second.data() + start, bytes, count);
      from += count, bytes += count, n -= count;
    }
  } catch (const std::bad_alloc&) {
    return -1;
  }
  return n == 0 ? 0 : H5FDwrite(h.under, type, H5P_DEFAULT, from, n, bytes);
}

herr_t flush(H5FD_t* f, hid_t, bool closing) { return H5FDflush(of(f).under, H5P_DEFAULT, closing); }

herr_t truncate(H5FD_t* f, hid_t, bool closing) {
  Handle& h = of(f);
  // The state is not cut off before the next one is there.
  if (h.state->back_ || H5FDget_eoa(h.under, H5FD_MEM_DEFAULT) < h.state->kept_) return 0;
  return H5FDtruncate(h.under, H5P_DEFAULT, closing);
}

herr_t lock(H5FD_t* f, bool write) { return H5FDlock(of(f).under, write); }
herr_t unlock(H5FD_t* f) { return H5FDunlock(of(f).under); }

hid_t driver() {
  static const hid_t id = [] {
    static const H5FD_mem_t separately[H5FD_MEM_NTYPES] = H5FD_FLMAP_DICHOTOMY;   // as HDF5's own
    static H5FD_class_t c;
    c.version = H5FD_CLASS_VERSION;
    c.value = static_cast<H5FD_class_value_t>(509);      // HDF5 leaves 256 to 511 to such drivers
    c.name = "gamut_kept_state";
    c.maxaddr = (static_cast<haddr_t>(1) << 62) - 1;
    c.fc_degree = H5F_CLOSE_WEAK;
    c.fapl_size = sizeof(Access);
    c.open = open;
    c.close = close;
    c.cmp = compare;
    c.query = query;
    c.get_eoa = end_of_allocated;
    c.set_eoa = set_end_of_allocated;
    c.get_eof = end_of_file;
    c.get_handle = handle;
    c.read = read;
    c.write = write;
    c.flush = flush;
    c.truncate = truncate;
    c.lock = lock;
    c.unlock = unlock;
    std::copy(separately, separately + H5FD_MEM_NTYPES, c.fl_map);
    return H5FDregister(&c);
  }();
  return id;
}

}  // namespace

namespace {
std::set<const KeptState*>& all_open() {
  static auto* s = new std::set<const KeptState*>();   // never freed, as a file can be closed when the process ends
  return *s;
}
}  // namespace

KeptState::KeptState(const FileState& made) : made_(made), process_(process_id()) { all_open().insert(this); }
KeptState::~KeptState() { all_open().erase(this); }
bool KeptState::has(const FileState& f) {
  // In a program that was forked, the file is the parent's.
  return f.id != 0 && std::any_of(all_open().begin(), all_open().end(), [&](const KeptState* s) { return s->process_ == process_id() && s->made_.same_file(f); });
}

bool KeptState::use(hid_t access, const std::shared_ptr<KeptState>& state) {
  const Access a{&state};
  return driver() >= 0 && H5Pset_driver(access, driver(), &a) >= 0;
}

void KeptState::marked() { marking_ = kept_ > 0; }

bool KeptState::write_held() {
  auto* under = static_cast<H5FD_t*>(under_);
  const haddr_t end = H5FDget_eoa(under, H5FD_MEM_DEFAULT);
  const auto length = [&](std::uint64_t page) {
    return page * kPage >= end ? 0 : static_cast<size_t>(std::min<std::uint64_t>(kPage, end - page * kPage));
  };
  // Pages that follow each other go in one piece, so that this takes as little time as it can.
  const auto put = [&](const Pages& pages) {
    std::vector<unsigned char> piece;
    for (auto p = pages.begin(); p != pages.end();) {
      const std::uint64_t first = p->first;
      piece.clear();
      for (std::uint64_t next = first; p != pages.end() && p->first == next; ++p, ++next) {
        piece.insert(piece.end(), p->second.begin(), p->second.begin() + static_cast<std::ptrdiff_t>(length(next)));
      }
      if (!piece.empty() &&
          H5FDwrite(under, H5FD_MEM_DEFAULT, H5P_DEFAULT, first * kPage, piece.size(), piece.data()) < 0) {
        return false;
      }
    }
    return true;
  };
  // With the mark, the rest, and then those pages as they are without it.  Before: what they replace.
  Pages last, before;
  std::vector<unsigned char> there(kPage);
  for (const auto& marked : marked_) {
    if (held_.count(marked.first) != 0) last.insert(held_.extract(marked.first));
  }
  // A page that is as it was is not written again.
  constexpr std::uint64_t kAtOnce = 64;
  std::vector<unsigned char> disk(kAtOnce * kPage);
  std::uint64_t from = 0, to = 0;      // the pages that `disk` has
  for (auto p = held_.begin(); p != held_.end();) {
    if (p->first >= to) {
      from = to = p->first;
      std::size_t bytes = 0;
      for (auto q = p; q != held_.end() && q->first == to && to - from < kAtOnce; ++q, ++to) bytes += length(to);
      if (bytes > 0 && H5FDread(under, H5FD_MEM_DEFAULT, H5P_DEFAULT, from * kPage, bytes, disk.data()) < 0) return false;
    }
    const unsigned char* was = disk.data() + (p->first - from) * kPage;
    if (std::memcmp(was, p->second.data(), length(p->first)) == 0) {
      p = held_.erase(p);
      continue;
    }
    before.emplace(p->first, std::vector<unsigned char>(was, was + kPage));
    ++p;
  }
  for (const auto& marked : marked_) {
    const size_t n = length(marked.first);
    if (n == 0) continue;
    if (H5FDread(under, H5FD_MEM_DEFAULT, H5P_DEFAULT, marked.first * kPage, n, there.data()) < 0) return false;
    before.emplace(marked.first, there);
    last.emplace(marked.first, there);            // where the next state has no other
  }
  const bool good = put(marked_) && put(held_) && put(last);
  if (!good) {
    // The disk took a part.  The last state is put back, its pages with the mark last; what the disk
    // did not take is there still.
    const auto put_back = [&](bool marked) {
      for (const auto& [page, bytes] : before) {
        const size_t n = length(page);
        if ((marked_.count(page) != 0) != marked || n == 0) continue;
        const auto same = [&, &was = bytes, at = page * kPage] {
          return H5FDread(under, H5FD_MEM_DEFAULT, H5P_DEFAULT, at, n, there.data()) >= 0 &&
                 std::memcmp(there.data(), was.data(), n) == 0;
        };
        if (same()) continue;
        // What counts is what is there afterwards: a write that fails can have done what was needed.
        (void)H5FDwrite(under, H5FD_MEM_DEFAULT, H5P_DEFAULT, page * kPage, n, bytes.data());
        if (!same()) return false;
      }
      return true;
    };
    broken_ = !(put_back(false) && put_back(true));
  }
  held_.clear();
  return good;
}

bool KeptState::whole() {
  auto* under = static_cast<H5FD_t*>(under_);
  if (under == nullptr) return false;
  if (kept_ > 0) {
    marking_ = false;
    marked_.clear();
    for (auto& [page, bytes] : top_) {      // the pages that the mark is in
      const auto with = held_.find(page);
      if (with != held_.end()) marked_.insert(*with);
      held_[page] = std::move(bytes);
    }
    top_.clear();
    if (!write_held()) return false;
  }
  kept_ = H5FDget_eoa(under, H5FD_MEM_DEFAULT);
  return H5FDtruncate(under, H5P_DEFAULT, false) >= 0;
}

}  // namespace internal
}  // namespace gamut_core
