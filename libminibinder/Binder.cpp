#include <minibinder/Binder.h>

#include <minibinder/ProxyBinder.h>

namespace minibinder {

BinderRef::BinderRef(std::shared_ptr<Binder> binder) : BinderRef(binder->ref()) {
}

Binder::Binder() : Binder({ reinterpret_cast<std::uintptr_t>(this), MINIB_PTR }) {
}

Binder::Binder(BinderRef ref) : mRef(ref) {
}

Binder::~Binder() {
    switch (mRef.type) {
    case MINIB_PTR: {
        sLocalsCache.removeExpired(mRef.ref);
        break;
    }
    case MINIB_HANDLE: {
        sHandlesCache.removeExpired(mRef.ref);
        break;
    }
    default: break;
    }
}

std::shared_ptr<Binder> Binder::at(BinderRef ref) {
    switch (ref.type) {
    case MINIB_PTR:    return sLocalsCache.get(ref.ref);
    case MINIB_HANDLE: return sHandlesCache.getOrCreateProxy(ref.ref);
    default:           return nullptr;
    }
}

void Binder::saveInCache(std::shared_ptr<Binder> binder) {
    switch (binder->mRef.type) {
    case MINIB_PTR: {
        sLocalsCache.set(binder);
        break;
    }
    case MINIB_HANDLE: {
        sHandlesCache.set(binder);
        break;
    }
    default: break;
    }
}

Binder::Cache &Binder::sLocalsCache = *new Binder::Cache;
Binder::Cache &Binder::sHandlesCache = *new Binder::Cache;

void Binder::Cache::removeExpired(std::uint64_t ref) {
    std::lock_guard lock(mMutex);
    auto it = mCache.find(ref);
    if (it != mCache.end() && it->second.expired())
        mCache.erase(it);
}

void Binder::Cache::set(std::shared_ptr<Binder> binder) {
    std::lock_guard lock(mMutex);
    setLocked(binder);
}

void Binder::Cache::setLocked(std::shared_ptr<Binder> binder) {
    mCache[binder->ref().ref] = binder;
}

std::shared_ptr<Binder> Binder::Cache::get(std::uint64_t ref) const {
    std::lock_guard lock(mMutex);
    return getLocked(ref);
}

std::shared_ptr<Binder> Binder::Cache::getOrCreateProxy(std::uint64_t ref) {
    std::lock_guard lock(mMutex);
    auto binder = getLocked(ref);
    if (!binder) {
        binder = std::make_shared<ProxyBinder>(Key{}, ref);
        binder->init();
        setLocked(binder);
    }
    return binder;
}

std::shared_ptr<Binder> Binder::Cache::getLocked(std::uint64_t ref) const {
    auto it = mCache.find(ref);
    if (it == mCache.end())
        return nullptr;
    auto binder = it->second.lock();
    if (!binder)
        return nullptr;
    return binder;
}

} // namespace minibinder
