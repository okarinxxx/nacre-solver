#ifndef NACRE_CBLS_LOGGER_FACTORY_H
#define NACRE_CBLS_LOGGER_FACTORY_H

#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "spdlog/sinks/base_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#include "spdlog/spdlog.h"
#include "nacre/cbls/env_settings.h"
#include "nacre/util/exception.h"
#include "nacre/util/filesystem.h"

namespace nacre::cbls {

namespace detail {

class PathFileSink final : public spdlog::sinks::base_sink<std::mutex> {
   public:
    PathFileSink(const std::filesystem::path& path, const bool truncate) {
        if (truncate) std::ofstream(path, std::ios::binary | std::ios::trunc).close();
        file_.open(path, std::ios::binary | std::ios::app);
        if (!file_) {
            throw nacre::util::Exception("ログファイルを開けません: path=" + util::PathToUtf8(path));
        }
    }

   protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        spdlog::memory_buf_t formatted;
        formatter_->format(msg, formatted);
        file_.write(formatted.data(), static_cast<std::streamsize>(formatted.size()));
        if (!file_) throw nacre::util::Exception("ログファイルへの書き込みに失敗しました。");
    }

    void flush_() override {
        file_.flush();
        if (!file_) throw nacre::util::Exception("ログファイルへの書き込みに失敗しました。");
    }

   private:
    std::ofstream file_;
};

}  // namespace detail

/**
 * @brief EnvSettings の設定に従い spdlog logger を生成する。
 *
 * console sink と（ログファイルパス指定時のみ）file sink を持つ logger を返す。
 * spdlog のグローバルレジストリには登録しない。
 * どちらの出力も無効な場合は sink を持たない logger となり、出力は捨てられる。
 *
 * @return 空でない。
 * @post 返り値の logger は level=debug / flush_on=debug で構成され、sink パターンは "%v" 固定。
 *       sink のレベルは Verbosity::Verbose で debug、それ以外で info となる。
 *       Verbosity::Silent では console sink を持たない。
 * @throws nacre::util::Exception ログファイルパス指定時に親フォルダの作成へ失敗した場合、
 *         またはログファイルを開けない場合。
 * @note 例外送出時は logger を返さず副作用 (フォルダ作成済み等) は巻き戻さない。
 * @note 生成された logger は複数スレッドからの出力に耐える。
 */
inline std::shared_ptr<spdlog::logger> CreateLogger(const std::string& name, const EnvSettings& settings) {
    const Verbosity verbosity = settings.GetVerbosity();
    const spdlog::level::level_enum sink_level =
        (verbosity == Verbosity::Verbose) ? spdlog::level::debug : spdlog::level::info;

    std::vector<spdlog::sink_ptr> sinks;

    if (verbosity != Verbosity::Silent) {
        auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        console_sink->set_pattern("%v");
        console_sink->set_level(sink_level);
        sinks.push_back(console_sink);
    }

    const std::filesystem::path& log_file_path = settings.GetLogFilePath();
    if (!log_file_path.empty()) {
        util::CreateParentDirectory(log_file_path);
        const bool truncate = !settings.IsLogFileAppend();
        auto file_sink = std::make_shared<detail::PathFileSink>(log_file_path, truncate);
        file_sink->set_pattern("%v");
        file_sink->set_level(sink_level);
        sinks.push_back(file_sink);
    }

    auto logger = std::make_shared<spdlog::logger>(name, sinks.begin(), sinks.end());
    logger->set_level(spdlog::level::debug);
    logger->flush_on(spdlog::level::debug);
    return logger;
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_LOGGER_FACTORY_H
