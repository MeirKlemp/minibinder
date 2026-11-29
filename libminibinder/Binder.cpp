#include <minibinder/Binder.h>

#include <minibinder/ProxyBinder.h>

using namespace minibinder;

BinderRef::BinderRef(std::shared_ptr<Binder> binder) : BinderRef(binder->getRef()) {
}

Binder::Binder() : Binder({ reinterpret_cast<std::uintptr_t>(this), MINIB_PTR }) {
}
Binder::Binder(BinderRef ref) : mRef(ref) {
    switch (ref.type) {
    case MINIB_PTR: {
        mLocalsCache.set(shared_from_this());
        break;
    }
    case MINIB_HANDLE: {
        mHandlesCache.set(shared_from_this());
        break;
    }
    default: break;
    }
}

std::shared_ptr<Binder> Binder::at(BinderRef ref) {
    switch (ref.type) {
    case MINIB_PTR:    return mLocalsCache.get(ref.ref);
    case MINIB_HANDLE: {
        auto binder = mHandlesCache.get(ref.ref);
        return binder ? binder : std::make_shared<ProxyBinder>(ref.ref);
    }
    default: return nullptr;
    }
}

Binder::Cache Binder::mLocalsCache;
Binder::Cache Binder::mHandlesCache;

#include <iostream>
void Binder::Cache::set(std::shared_ptr<Binder> binder) {
    std::cout << "set binder ref = " << binder->getRef().ref << std::endl;
    std::lock_guard lock(mMutex);
    mCache[binder->getRef().ref] = binder;
}

std::shared_ptr<Binder> Binder::Cache::get(uint64_t ref) const {
    std::cout << "get binder ref = " << ref << std::endl;
    std::lock_guard lock(mMutex);
    auto it = mCache.find(ref);
    if (it == mCache.end())
        return nullptr;
    auto binder = it->second.lock();
    if (!binder)
        return nullptr;
    return binder;
}
