#ifndef LIBMINIBINDER_BINDER_H_
#define LIBMINIBINDER_BINDER_H_

#include <uapi/minibinder_flags.h>

#include <cstdint>
#include <memory>

namespace minibinder {

class Parcel;

class Binder : std::enable_shared_from_this<Binder> {
  public:
    struct Ref {
        std::uint64_t ref;
        std::uint32_t type;
    };

  public:
    virtual std::shared_ptr<Parcel> transact(std::uint32_t code,
                                             std::shared_ptr<const Parcel> data,
                                             std::uint32_t flags) = 0;

    Ref getRef() const {
        return ref;
    };

    static std::shared_ptr<Binder> at(Binder::Ref ref) {
        if (ref.type != MINIB_PTR)
            return nullptr;
        auto ptr = static_cast<std::uintptr_t>(ref.ref);
        auto binder = reinterpret_cast<Binder *>(ptr);
        return std::shared_ptr<Binder>(binder);
    }

  protected:
    Binder()
        : Binder(
              { static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this)),
                MINIB_PTR }) {};
    Binder(Ref ref) : ref(ref) {};

  private:
    Ref ref;
};

} // namespace minibinder

#endif
