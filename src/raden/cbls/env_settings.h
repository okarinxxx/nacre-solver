#ifndef RADEN_CBLS_ENV_SETTINGS_H
#define RADEN_CBLS_ENV_SETTINGS_H

#include <cstdint>
#include <filesystem>

namespace raden::cbls {

/**
 * @brief 進行メッセージの詳細度。
 *
 * 「どれだけ出すか」だけを表し、「どこへ出すか」は表さない。コンソールは Silent で沈黙するが、
 * ログファイルは EnvSettings::SetLogFilePath() が指定されている限り本設定と独立に書かれる。
 */
enum class Verbosity : std::uint8_t {
    Silent,
    Normal,
    Verbose,
};

/**
 * @brief 求解アルゴリズムに依存しない実行環境の設定。
 *
 * ここが宛先を決めるのは進行メッセージ (探索の開始・終了・打ち切り理由といった
 * ナレーション) のみである。
 */
class EnvSettings {
   public:
    void SetInitialRandomSeed(std::uint64_t seed) { initial_random_seed_ = seed; }
    std::uint64_t GetInitialRandomSeed() const { return initial_random_seed_; }

    void SetVerbosity(Verbosity verbosity) { verbosity_ = verbosity; }
    Verbosity GetVerbosity() const { return verbosity_; }

    /**
     * @brief 進行メッセージのログファイルの出力先 (ファイル名を含むフルパス) を設定する。空パス (既定) はファイルへ
     *   出さない。
     */
    void SetLogFilePath(const std::filesystem::path& log_file_path) { log_file_path_ = log_file_path; }
    const std::filesystem::path& GetLogFilePath() const { return log_file_path_; }

    /**
     * @brief 真ならログファイルへ追記し、偽なら上書きする。既定は追記。
     * @note 他プロセスや呼び出し側が同一ファイルを開いたまま追記する構成は想定しない。
     *       ハンドルが 2 つ存在する状態での書き込み交錯やローテーションは保護されない。
     */
    void SetLogFileAppend(bool log_file_append) { log_file_append_ = log_file_append; }
    bool IsLogFileAppend() const { return log_file_append_; }

   private:
    std::uint64_t initial_random_seed_ = 0;
    Verbosity verbosity_ = Verbosity::Normal;
    std::filesystem::path log_file_path_;
    bool log_file_append_ = true;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ENV_SETTINGS_H
