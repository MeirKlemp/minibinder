#ifndef LIBMINIBINDER_BINDER_H_
#define LIBMINIBINDER_BINDER_H_

#include "Parcel.h"

#include <uapi/minibinder_flags.h>

#include <stdint.h>
#include <memory>

namespace minibinder {

struct BinderRef {
    uint64_t ref;
    uint32_t type;
};

class Binder {
  public:
    virtual std::shared_ptr<Parcel>
    transact(uint32_t code, std::shared_ptr<const Parcel> data, uint32_t flags) = 0;

    BinderRef getRef() const {
        return ref;
    };

  protected:
    Binder() : Binder({ (uint64_t)(uintptr_t)this, MINIB_PTR }) {};
    Binder(BinderRef ref) : ref(ref) {};

  private:
    BinderRef ref;
};

} // namespace minibinder

#endif
