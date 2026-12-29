#include "device.h"

namespace chubby {
  Json Device::prepare(const Json &options) {
    std::lock_guard lock(mutex);
    if (hive) {
      require(options.is_null() && hive->state().members.contains(self));
      auto file = hive->invite(key.get(), release);
      return pending.is_null() ? file : pending;
    }
    require(pending.is_null());
    std::optional<Household> next = Household::create(key.get(), 0);
    auto access = local;
    std::string password;
    if (!options.is_null()) {
      auto policy = configuration(options, self);
      next = next->configure(key.get(), policy);
      password = options.at("managementPassword").get<std::string>();
    }
    access.rules.try_emplace("", "ask", "");
    auto invitation = next->invite(key.get(), release, password);
    save(next, invitation, access);
    local = std::move(access);
    sessions.set_rule(access_mode(local.rules.at("").first), local.rules.at("").second);
    hive = std::move(next);
    pending = std::move(invitation);
    load_policy();
    return pending;
  }

  Json Device::draft() const {
    require(hive && !pending.is_null() && hive->state().members.size() == 1 && hive->state().members.contains(self));
    return describe(hive->state().policy);
  }

  Json Device::recover(std::string_view password) const {
    draft();  // Only a Hive that hasn't begun yet.
    hive->invite(key.get(), release, password);
    return pending;
  }
}
