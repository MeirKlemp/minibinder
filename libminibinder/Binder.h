#ifndef LIBMINIBINDER_BINDER_H_
#define LIBMINIBINDER_BINDER_H_

#include <uapi/minibinder_flags.h>

#include <stdint.h>
#include <memory>

namespace minibinder {

class Parcel;

class Binder {
  public:
    struct Ref {
        uint64_t ref;
        uint32_t type;
    };

  public:
    virtual std::shared_ptr<Parcel>
    transact(uint32_t code, std::shared_ptr<const Parcel> data, uint32_t flags) = 0;

    Ref getRef() const {
        return ref;
    };

  protected:
    Binder() : Binder({ (uint64_t)(uintptr_t)this, MINIB_PTR }) {};
    Binder(Ref ref) : ref(ref) {};

  private:
    Ref ref;
};

} // namespace minibinder

#endif
