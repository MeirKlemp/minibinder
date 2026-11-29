#ifndef LIBMINIBINDER_BINDER_H_
#define LIBMINIBINDER_BINDER_H_

#include <minibinder/Export.h>

#include <uapi/minibinder_flags.h>

#include <cstdint>
#include <memory>

namespace minibinder {

class Parcel;
class Binder;

struct BinderRef {
    std::uint64_t ref;
    std::uint32_t type;

    BinderRef(std::uint64_t ref, std::uint32_t type) : ref(ref), type(type) {
    }
    BinderRef(std::shared_ptr<Binder> binder);
};

class MINIB_API Binder : public std::enable_shared_from_this<Binder> {
  public:
  public:
    virtual std::shared_ptr<const Parcel>
    transact(std::uint32_t code, std::shared_ptr<const Parcel> data,
             std::uint32_t flags) = 0;

    BinderRef getRef() const {
        return ref;
    };

    static std::shared_ptr<Binder> at(BinderRef ref) {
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
    Binder(BinderRef ref) : ref(ref) {};

  private:
    BinderRef ref;
};

} // namespace minibinder

#endif
