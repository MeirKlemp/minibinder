#ifndef LIBMINIBINDER_BINDER_H_
#define LIBMINIBINDER_BINDER_H_

#include <minibinder/Export.h>

#include <uapi/minibinder_flags.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace minibinder {

class Parcel;
class Binder;

struct MINIB_API BinderRef {
    std::uint64_t ref;
    std::uint32_t type;

    BinderRef(std::uint64_t ref, std::uint32_t type) : ref(ref), type(type) {
    }
    BinderRef(std::shared_ptr<Binder> binder);
};

class MINIB_API Binder : public std::enable_shared_from_this<Binder> {

  public:
    virtual std::shared_ptr<const Parcel>
    transact(std::uint32_t code, std::shared_ptr<const Parcel> data,
             std::uint32_t flags) = 0;

    BinderRef getRef() const {
        return mRef;
    };

    static std::shared_ptr<Binder> at(BinderRef ref);

  protected:
    Binder();
    Binder(BinderRef ref);

  private:
    BinderRef mRef;

  private:
    class Cache {
      public:
        void set(std::shared_ptr<Binder> binder);
        std::shared_ptr<Binder> get(uint64_t ref) const;

      private:
        mutable std::mutex mMutex;
        std::unordered_map<uint64_t, std::weak_ptr<Binder>> mCache;
    };

    static Cache mLocalsCache;
    static Cache mHandlesCache;
};

} // namespace minibinder

#endif
