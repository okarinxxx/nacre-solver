#ifndef RADEN_CBLS_ENV_H
#define RADEN_CBLS_ENV_H

#include "raden/cbls/env_settings.h"

namespace raden::cbls {

/**
 * @brief ソルバー間で共有される環境情報を保持するクラス。
 */
class Env {
   public:
    const EnvSettings& GetSettings() const { return settings_; }
    EnvSettings& GetSettings() { return settings_; }

   private:
    EnvSettings settings_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ENV_H
