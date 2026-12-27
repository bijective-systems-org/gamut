// Arrays made of parts of other arrays, read from them as they are needed: a
// revision of a study larger than memory is written without holding it.
// Internal.
#ifndef GAMUT_EXCHANGE_COMPOSE_HPP
#define GAMUT_EXCHANGE_COMPOSE_HPP

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include "array.hpp"
#include "storage.hpp"
#include "types.hpp"

namespace gamut_core {
namespace exchange {

// `first`, then `second`.
template <class T>
class Joined : public Source<T> {
 public:
  Joined(Array<T> first, Array<T> second)
      : first_(std::move(first)), second_(std::move(second)) {}
  std::size_t size() const override { return first_.size() + second_.size(); }
  std::size_t step() const override {
    return first_.source() != nullptr ? first_.source()->step() : Source<T>::kStep;
  }
  void read(std::size_t from, std::size_t n, T* out) const override {
    const std::size_t split = first_.size();
    if (from < split) {
      const std::size_t part = std::min(n, split - from);
      first_.read(from, part, out);
      from += part;
      n -= part;
      out += part;
    }
    if (n > 0) second_.read(from - split, n, out);
  }

 private:
  Array<T> first_, second_;
};

template <class T>
Array<T> joined(const Array<T>& first, const Array<T>& second) {
  if (second.empty()) return first;
  if (first.empty()) return second;
  return Array<T>(std::make_shared<Joined<T>>(first, second));
}

// `n` times one value.
template <class T>
class Repeated : public Source<T> {
 public:
  Repeated(T value, std::size_t n) : value_(value), size_(n) {}
  std::size_t size() const override { return size_; }
  void read(std::size_t, std::size_t n, T* out) const override { std::fill(out, out + n, value_); }

 private:
  T value_;
  std::size_t size_;
};

template <class T>
Array<T> repeated(T value, std::size_t n) {
  return Array<T>(std::make_shared<Repeated<T>>(value, n));
}

// Some positions of an array in the order they are wanted, one group after
// another: a row's sites, or an instance's.
struct Group {
  std::size_t from = 0;    // the first position the group takes from
  std::size_t count = 0;
  std::size_t perm = 0;    // where its order starts in Order
};
// Position i of a group is its from + order[perm + i]; null for the order the
// array has.
using Order = std::shared_ptr<const std::vector<std::size_t>>;

// The groups of `in`, whose positions hold `block` values each, `shift[g]`
// added to the values of group g when given.
template <class T>
class Regrouped : public Source<T> {
 public:
  Regrouped(Array<T> in, std::vector<Group> groups, Order order, std::size_t block,
            std::vector<T> shift)
      : in_(std::move(in)), groups_(std::move(groups)), order_(std::move(order)), block_(block),
        shift_(std::move(shift)), window_(in_) {
    starts_.reserve(groups_.size() + 1);
    starts_.push_back(0);
    for (const Group& g : groups_) starts_.push_back(starts_.back() + g.count * block_);
  }
  std::size_t size() const override { return starts_.back(); }
  std::size_t step() const override {
    return in_.source() != nullptr ? in_.source()->step() : Source<T>::kStep;
  }
  void read(std::size_t from, std::size_t n, T* out) const override {
    std::size_t g = static_cast<std::size_t>(
        std::upper_bound(starts_.begin(), starts_.end(), from) - starts_.begin() - 1);
    while (n > 0) {
      const std::size_t inside = from - starts_[g];
      const std::size_t part = std::min(n, starts_[g + 1] - from);
      if (part > 0) read_group(g, inside, part, out);
      from += part;
      n -= part;
      out += part;
      ++g;
    }
  }

 private:
  void read_group(std::size_t g, std::size_t inside, std::size_t n, T* out) const {
    const Group& group = groups_[g];
    if (!order_) {
      in_.read(group.from * block_ + inside, n, out);
    } else {
      // Any of its values can be wanted first, so the group is held whole.
      if (group.count > default_memory() / sizeof(T) / block_) {
        throw Error("V2",
                    "the sites or cells are in another order than in the study they are added to, and "
                    "putting one row in order takes " +
                        bytes_text(std::uint64_t(group.count) * block_ * sizeof(T)) +
                        " of memory; supply them in the study's order");
      }
      const T* values = window_.at(group.from * block_, group.count * block_);
      const std::size_t* order = order_->data() + group.perm;
      for (std::size_t done = 0; done < n;) {
        const std::size_t i = (inside + done) / block_, at = (inside + done) % block_;
        const std::size_t part = std::min(n - done, block_ - at);
        std::copy_n(values + order[i] * block_ + at, part, out + done);
        done += part;
      }
    }
    if (shift_.empty()) return;
    for (std::size_t k = 0; k < n; ++k) out[k] = static_cast<T>(out[k] + shift_[g]);
  }

  Array<T> in_;
  std::vector<Group> groups_;
  Order order_;
  std::size_t block_;
  std::vector<T> shift_;
  std::vector<std::size_t> starts_;   // of each group in the values given
  mutable Window<T> window_;          // the group last read
};

template <class T>
Array<T> regrouped(const Array<T>& in, std::vector<Group> groups, const Order& order,
                   std::size_t block, std::vector<T> shift = {}) {
  std::size_t n = 0;
  for (const Group& g : groups) n += g.count;
  if (n == 0 || block == 0) return {};
  return Array<T>(std::make_shared<Regrouped<T>>(in, std::move(groups), order, block,
                                                 std::move(shift)));
}

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_COMPOSE_HPP
