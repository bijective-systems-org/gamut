// The arrays of a study: held in memory, or read from where they are stored
// as they are needed. Code that uses an array need not know which, and never
// sees a value whose checks have not been made (SPEC.md 4.1): a stored array
// makes them itself before it gives anything out. Internal.
#ifndef GAMUT_EXCHANGE_ARRAY_HPP
#define GAMUT_EXCHANGE_ARRAY_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace gamut_core {
namespace exchange {

// A checksum of values in order, to compare what a file gives back with what
// was written when the values themselves are no longer at hand.
class Checksum {
 public:
  void add(const void* data, std::size_t bytes);
  std::uint32_t value() const { return value_; }

 private:
  std::uint32_t value_ = 0;
};

// Values that are not in memory: in an open file, or composed from other
// arrays. Read only, and the same values at every read.
template <class T>
class Source {
 public:
  virtual ~Source() = default;
  virtual std::size_t size() const = 0;
  // The values [first, first + n), which lie within the array, into `out`.
  // Throws what the values or the file they come from fail.
  virtual void read(std::size_t first, std::size_t n, T* out) const = 0;
  // How many consecutive values are best read together, from a multiple of
  // that number on. At least 1.
  virtual std::size_t step() const { return kStep; }
  // All of them, for an array that is wanted whole. A source with a budget
  // refuses here what does not fit it (V2).
  virtual std::vector<T> whole() const {
    std::vector<T> out(size());
    if (!out.empty()) read(0, out.size(), out.data());
    return out;
  }

  static constexpr std::size_t kStep = std::size_t(1) << 16;
};

// Values in C order. Copies share the values until one of them is changed,
// so a study can be copied to change its declarations. Reading a stored
// array like a vector, by index, iterator or conversion, first brings the
// whole array into memory, once for every copy. Code meant for arrays larger
// than memory uses read, each_block or Window.
// What a buffer holds when a read into it failed: nothing that passes for a
// value.
template <class T>
T no_value() {
  if constexpr (std::is_floating_point<T>::value) return std::numeric_limits<T>::quiet_NaN();
  return std::is_signed<T>::value && sizeof(T) == 8 ? static_cast<T>(-9223372036854775806LL)
                                                    : static_cast<T>(-1);
}

template <class T>
class Array {
 public:
  using value_type = T;
  using Vector = std::vector<T>;

  Array() = default;
  Array(Vector values) {
    if (!values.empty()) state_ = std::make_shared<State>(std::move(values));
  }
  Array(std::initializer_list<T> values) : Array(Vector(values)) {}
  explicit Array(std::shared_ptr<const Source<T>> source)
      : state_(std::make_shared<State>(std::move(source))) {}

  std::size_t size() const {
    if (!state_) return 0;
    return state_->source ? state_->source->size() : state_->values.size();
  }
  bool empty() const { return size() == 0; }
  // Whether both hold the same values because one is a copy of the other.
  bool shares(const Array& o) const {
    return state_ == o.state_ || (source() != nullptr && source() == o.source());
  }
  bool in_memory() const { return !state_ || state_->loaded; }
  // The source of an array not made in memory, or null.
  const Source<T>* source() const { return state_ ? state_->source.get() : nullptr; }

  const Vector& held() const {
    static const Vector none;
    if (!state_) return none;
    if (!state_->loaded) {
      std::lock_guard<std::mutex> guard(state_->loading);
      if (!state_->loaded) {
        state_->values = state_->source->whole();
        state_->loaded = true;
      }
    }
    return state_->values;
  }
  operator const Vector&() const { return held(); }
  const T& operator[](std::size_t i) const { return held()[i]; }
  const T* data() const { return held().data(); }
  const T& front() const { return held().front(); }
  const T& back() const { return held().back(); }
  typename Vector::const_iterator begin() const { return held().begin(); }
  typename Vector::const_iterator end() const { return held().end(); }

  // The checksum of all values, of an array whose values went to a file as
  // they came or were composed. They are decided then.
  const std::optional<std::uint32_t>& checksum() const {
    static const std::optional<std::uint32_t> none;
    return state_ ? state_->checksum : none;
  }
  void set_checksum(std::uint32_t sum) const { state_->checksum = sum; }

  // The values as a vector to change, this array's own from then on.
  Vector& edit() {
    if (!state_) {
      state_ = std::make_shared<State>(Vector());
    } else if (state_->source || state_.use_count() > 1) {
      state_ = std::make_shared<State>(Vector(held()));
    }
    return state_->values;
  }

  void read(std::size_t first, std::size_t n, T* out) const {
    if (n == 0) return;
    if (in_memory()) {
      std::memcpy(out, held().data() + first, n * sizeof(T));
    } else {
      state_->source->read(first, n, out);
    }
  }

  // Calls visit(first, values, n) for consecutive blocks from the start, in
  // bounded memory: one block for an array in memory, and otherwise blocks
  // of whole steps of at most `most` bytes, or of one step where that is more.
  template <class Visit>
  void each_block(Visit visit, std::size_t most = kBlockBytes) const {
    const std::size_t n = size();
    if (n == 0) return;
    if (in_memory()) {
      visit(std::size_t(0), held().data(), n);
      return;
    }
    const std::size_t step = state_->source->step();
    const std::size_t block = step * std::max<std::size_t>(1, most / sizeof(T) / step);
    Vector buffer(std::min(block, n));
    for (std::size_t first = 0; first < n; first += block) {
      const std::size_t count = std::min(block, n - first);
      state_->source->read(first, count, buffer.data());
      visit(first, static_cast<const T*>(buffer.data()), count);
    }
  }

  static constexpr std::size_t kBlockBytes = std::size_t(1) << 22;

 private:
  static_assert(std::is_trivially_copyable<T>::value, "an array holds plain numbers");
  struct State {
    explicit State(Vector v) : values(std::move(v)), loaded(true) {}
    explicit State(std::shared_ptr<const Source<T>> s) : source(std::move(s)) {}
    std::shared_ptr<const Source<T>> source;
    Vector values;
    std::atomic<bool> loaded{false};
    std::mutex loading;
    std::optional<std::uint32_t> checksum;
  };

  std::shared_ptr<State> state_;   // null: no values
};

// Reads parts of one array near each other, in rising order for the most
// part, without reading a stored block again for each. The pointer given is
// valid until the next call.
template <class T>
class Window {
 public:
  explicit Window(const Array<T>& array) : array_(array) {}

  const T* at(std::size_t first, std::size_t n) {
    if (array_.in_memory()) return array_.held().data() + first;
    if (n == 0) return buffer_.data();
    if (first < first_ || first + n > first_ + buffer_.size()) {
      const std::size_t step = array_.source()->step();
      const std::size_t from = first - first % step;
      const std::size_t need = first + n - from;
      std::size_t count = need % step == 0 ? need : need + (step - need % step);
      count = std::min(count, array_.size() - from);
      buffer_.resize(count);
      first_ = from;
      try {
        array_.read(from, count, buffer_.data());
      } catch (...) {
        buffer_.clear();
        throw;
      }
    }
    return buffer_.data() + (first - first_);
  }
  T at(std::size_t i) { return *at(i, 1); }

 private:
  const Array<T>& array_;
  std::vector<T> buffer_;
  std::size_t first_ = 0;
};

// While one lives, what a file holds is compared with what was written into it
// by the checksum taken as it was written. Two arrays are never found equal
// by their checksums otherwise.
class ReadingBack {
 public:
  ReadingBack() { active() = true; }
  ~ReadingBack() { active() = false; }
  ReadingBack(const ReadingBack&) = delete;
  ReadingBack& operator=(const ReadingBack&) = delete;
  static bool& active() {
    static thread_local bool on = false;
    return on;
  }
};

// Equal bit for bit, so 0 and -0 differ and equal NaN payloads agree. In
// bounded memory when either is stored.
template <class T>
bool same_bits(const Array<T>& a, const Array<T>& b) {
  if (a.size() != b.size()) return false;
  if (a.shares(b)) return true;
  if (ReadingBack::active() && (b.checksum() || a.checksum())) {
    const Array<T>& given = b.checksum() ? b : a;
    Checksum sum;
    (b.checksum() ? a : b).each_block([&](std::size_t, const T* values, std::size_t n) {
      sum.add(values, n * sizeof(T));
    });
    return sum.value() == *given.checksum();
  }
  bool same = true;
  Window<T> other(b);
  a.each_block([&](std::size_t first, const T* values, std::size_t n) {
    for (std::size_t at = 0; same && at < n;) {
      const std::size_t part = std::min(n - at, Array<T>::kBlockBytes / sizeof(T));
      same = std::memcmp(values + at, other.at(first + at, part), part * sizeof(T)) == 0;
      at += part;
    }
  });
  return same;
}

// Of integers, for which equal numbers have equal bits.
template <class T>
bool operator==(const Array<T>& a, const Array<T>& b) {
  static_assert(std::is_integral<T>::value, "floating-point arrays are compared by same_bits");
  return same_bits(a, b);
}
template <class T>
bool operator!=(const Array<T>& a, const Array<T>& b) {
  return !(a == b);
}
// Equal as numbers, so 0 equals -0.
template <class T>
bool operator==(const Array<T>& a, const std::vector<T>& b) {
  return a.held() == b;
}
template <class T>
bool operator!=(const Array<T>& a, const std::vector<T>& b) {
  return !(a == b);
}

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_ARRAY_HPP
