#ifndef LIBMINIBINDER_PROXY_BINDER_H_
#define LIBMINIBINDER_PROXY_BINDER_H_

#include <minibinder/Export.h>
#include <minibinder/Binder.h>

namespace minibinder {

class MINIB_API ProxyBinder final : public Binder::Keyed {
  public:
    ProxyBinder(Key key, uint64_t handle) : Keyed(key, { handle, MINIB_HANDLE }) {};

    void init() override;
    ~ProxyBinder();

    std::unique_ptr<Parcel> transact(uint32_t code, std::unique_ptr<Parcel> data,
                                     uint32_t flags) override;

  private:
    bool mAcquired = false;
};

} // namespace minibinder

#endif
