#include <minibinder/Binder.h>

#include <minibinder/ProxyBinder.h>

namespace minibinder {

BinderRef::BinderRef(std::shared_ptr<Binder> binder) : BinderRef(binder->getRef()) {
}

Binder::Binder() : Binder({ reinterpret_cast<std::uintptr_t>(this), MINIB_PTR }) {
}
Binder::Binder(BinderRef ref) : mRef(ref) {
}

std::shared_ptr<Binder> Binder::at(BinderRef ref) {
    switch (ref.type) {
    case MINIB_PTR:    return mLocalsCache.get(ref.ref);
    case MINIB_HANDLE: {
        // TODO: check race condition here.
        auto binder = mHandlesCache.get(ref.ref);
        return binder ? binder : create<ProxyBinder>(ref.ref);
    }
    default: return nullptr;
    }
}

void Binder::saveInCache(std::shared_ptr<Binder> binder) {
    switch (binder->mRef.type) {
    case MINIB_PTR: {
        mLocalsCache.set(binder);
        break;
    }
    case MINIB_HANDLE: {
        mHandlesCache.set(binder);
        break;
    }
    default: break;
    }
}

Binder::Cache Binder::mLocalsCache;
Binder::Cache Binder::mHandlesCache;

void Binder::Cache::set(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    mCache[binder->getRef().ref] = binder;
}

std::shared_ptr<Binder> Binder::Cache::get(uint64_t ref) const {
    std::lock_guard lock(mMutex);
    auto it = mCache.find(ref);
    if (it == mCache.end())
        return nullptr;
    auto binder = it->second.lock();
    if (!binder)
        return nullptr;
    return binder;
}

} // namespace minibinder
