#pragma once

#include "pyc_bits.hpp"
#include "pyc_component.hpp"

namespace pyc::cpp {

// Generated register. Staging and publish live here; the clock-edge protocol
// comes from ClockedElement, which calls sample() and tick_commit().
template <unsigned Width>
class pycReg : public ClockedElement<pycReg<Width>> {
  using Base = ClockedElement<pycReg<Width>>;
  using change_mask_t = typename Base::change_mask_t;

public:
  pycReg(Wire<1> &clk, Wire<1> &rst, Wire<Width> &d, Wire<Width> &init,
         Wire<Width> &q, const Wire<1> *writeIntentEn = nullptr)
      : Base(clk), rst(rst), d(d), init(init), q(q),
        writeIntentEn(writeIntentEn) {}

  // Applies a pending edge and reports whether the visible output changed.
  inline change_mask_t tick_commit() {
    if (__builtin_expect(!this->pending, 1))
      return 0;
    this->pending = false;
    const bool changed = q != qNext;
    if (changed)
      q = qNext;
    return changed ? Base::kChanged : change_mask_t{0};
  }

  bool sample() {
    const bool r = rst.toBool();
    qNext = r ? init : d;
    // The data path holds when disabled; the enable only tags write intent.
    return !writeIntentEn || r | writeIntentEn->toBool();
  }

  Wire<1> &rst;
  Wire<Width> &d;
  Wire<Width> &init;
  Wire<Width> &q;

  Wire<Width> qNext{};
  const Wire<1> *writeIntentEn;
};

} // namespace pyc::cpp
