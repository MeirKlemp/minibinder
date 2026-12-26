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
    virtual std::unique_ptr<Parcel> transact(std::uint32_t code,
                                             std::unique_ptr<Parcel> data,
                                             std::uint32_t flags) = 0;
    virtual ~Binder();

    BinderRef ref() const {
        return mRef;
    };

    static std::shared_ptr<Binder> at(BinderRef ref);

    template <class T, class... Args>
        requires std::is_base_of_v<Binder, T>
    static std::shared_ptr<T> create(Args &&...args);

    Binder(const Binder &) = delete;
    Binder &operator=(const Binder &) = delete;

    class Keyed;

  protected:
    class Key {
        friend class Binder;
        explicit Key() = default;
    };

    Binder();
    Binder(BinderRef ref);
    virtual void init() {};

  private:
    BinderRef mRef;

  private:
    class Cache {
      public:
        void set(std::shared_ptr<Binder> binder);
        std::shared_ptr<Binder> get(std::uint64_t ref) const;
        std::shared_ptr<Binder> getOrCreateProxy(std::uint64_t ref);
        void removeExpired(std::uint64_t ref);

      private:
        void setLocked(std::shared_ptr<Binder> binder);
        std::shared_ptr<Binder> getLocked(std::uint64_t ref) const;

      private:
        mutable std::mutex mMutex;
        std::unordered_map<std::uint64_t, std::weak_ptr<Binder>> mCache;
    };

    static Cache &sLocalsCache;
    static Cache &sHandlesCache;

    static void saveInCache(std::shared_ptr<Binder> binder);

  private:
    struct Token {};
    virtual void must_be_created_via_Binder_create(Token) = 0;

    template <class T> struct Sealed final : T {
        using T::T;
        void must_be_created_via_Binder_create(Token) override {
        }
    };
};

class Binder::Keyed : public Binder {
    void must_be_created_via_Binder_create(Token) final {
    }

  protected:
    explicit Keyed(Key) {
    }
    explicit Keyed(Key, BinderRef ref) : Binder(ref) {
    }
};

template <class T, class... Args>
    requires std::is_base_of_v<Binder, T>
std::shared_ptr<T> Binder::create(Args &&...args) {
    std::shared_ptr<T> p;
    if constexpr (std::is_base_of_v<Keyed, T>)
        p = std::make_shared<T>(Key{}, std::forward<Args>(args)...);
    else
        p = std::make_shared<Sealed<T>>(std::forward<Args>(args)...);
    saveInCache(p);
    static_cast<Binder &>(*p).init();
    return p;
}

} // namespace minibinder

#endif
