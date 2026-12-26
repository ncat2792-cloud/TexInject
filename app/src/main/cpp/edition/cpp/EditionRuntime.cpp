#include "core/Edition.h"
#include "core/Runtime.h"

namespace infinite {
namespace {

class OpenEdition final : public EditionServices {
public:
    OpenEdition() : localSession(std::make_shared<auth::Session>()) {}

    std::string_view name() const override { return "open"; }
    std::string configSignature(const cJSON*) const override { return ""; }
    std::shared_ptr<auth::Session> session() override { return localSession; }
    void admit(ControlAccess) override {}
    std::span<const QueryRoute> queries() const override { return {}; }
    std::span<const ActionRoute> actions() const override { return {}; }

    std::string resolveWebUiUrl(const std::function<void()>&) const override {
        throw Error("web_disabled", "当前版本未启用远程 WebUI");
    }

private:
    std::shared_ptr<auth::Session> localSession;
};

}

std::shared_ptr<EditionServices> createEditionServices(const std::string&, const cJSON*) {
    return std::make_shared<OpenEdition>();
}

}
