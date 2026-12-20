#pragma once
#include <filesystem>
#include <memory>
#include <string_view>
namespace eternal::host { class Host; }
namespace eternal::adapter {
namespace maintenance { struct Scope; }
class MaintenanceAdmission final {
    std::shared_ptr<const maintenance::Scope> scope_;
    bool primary_{},secondary_{};
public:
    MaintenanceAdmission()=default;
    ~MaintenanceAdmission();
    MaintenanceAdmission(const MaintenanceAdmission&)=delete;
    MaintenanceAdmission& operator=(const MaintenanceAdmission&)=delete;
    void enable(eternal::host::Host&,const std::filesystem::path&,std::string_view);
    void disable() noexcept;
};
}
