#ifndef LIBMINIBINDER_PROXY_BINDER_H_
#define LIBMINIBINDER_PROXY_BINDER_H_

#include "Binder.h"

namespace minibinder {

class ProxyBinder : public Binder {
  public:
    ProxyBinder(uint64_t handle) : Binder({ handle, MINIB_HANDLE }) {};

    std::shared_ptr<Parcel> transact(uint32_t code,
                                     std::shared_ptr<const Parcel> data,
                                     uint32_t flags) override;
};

} // namespace minibinder

#endif
