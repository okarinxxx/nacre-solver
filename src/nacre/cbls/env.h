#ifndef NACRE_CBLS_ENV_H
#define NACRE_CBLS_ENV_H

#include "nacre/cbls/env_settings.h"

namespace nacre::cbls {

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

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_ENV_H
