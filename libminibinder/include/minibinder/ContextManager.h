#ifndef LIBMINIBINDER_CONTEXT_MANAGER_H_
#define LIBMINIBINDER_CONTEXT_MANAGER_H_

#include <minibinder/Export.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace minibinder {

class Binder;

class MINIB_API ContextManager {
  public:
    virtual bool registerService(std::string_view name,
                                 std::shared_ptr<Binder> service) = 0;

    virtual std::shared_ptr<Binder> getService(std::string_view name) = 0;

    virtual std::optional<std::vector<std::string>> getServiceNames() = 0;

    virtual ~ContextManager() {};
};

class MINIB_API ContextManagerProxy : public ContextManager {
  public:
    ContextManagerProxy();

    bool registerService(std::string_view name,
                         std::shared_ptr<Binder> service) override;

    std::shared_ptr<Binder> getService(std::string_view name) override;

    std::optional<std::vector<std::string>> getServiceNames() override;

  private:
    std::shared_ptr<Binder> mContextBinder;
};

}; // namespace minibinder

#endif
