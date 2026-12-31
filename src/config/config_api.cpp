// SPDX-License-Identifier: LGPL-2.1-or-later
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "config/config.hpp"
#include "config/text.hpp"

#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

ag4_config& require(ag4_config* config) {
    if (!config) throw ag4::Failure(AG4_INVALID_ARGUMENT, "config is null");
    return *config;
}

const ag4_config& require(const ag4_config* config) {
    if (!config) throw ag4::Failure(AG4_INVALID_ARGUMENT, "config is null");
    return *config;
}

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_config_create(ag4_config** out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!out) throw ag4::Failure(AG4_INVALID_ARGUMENT, "out is null");
        *out = new ag4_config;
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_config_set_int(ag4_config* config, int32_t option, int64_t value, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        ag4_config& c = require(config);
        std::lock_guard<std::mutex> lock(c.mutex);
        c.values.set_int(option, value);
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_config_set_string(ag4_config* config, int32_t option, const char* value_utf8, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        ag4_config& c = require(config);
        if (!value_utf8) throw ag4::Failure(AG4_INVALID_ARGUMENT, "value is null");
        std::lock_guard<std::mutex> lock(c.mutex);
        c.values.set_string(option, value_utf8);
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_config_get_int(const ag4_config* config, int32_t option, int64_t* value, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        const ag4_config& c = require(config);
        if (!value) throw ag4::Failure(AG4_INVALID_ARGUMENT, "value is null");
        std::lock_guard<std::mutex> lock(c.mutex);
        *value = c.values.get_int(option);
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_config_get_string(const ag4_config* config, int32_t option, char* buf, int32_t buf_size, int32_t* needed,
                                          ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        const ag4_config& c = require(config);
        std::lock_guard<std::mutex> lock(c.mutex);
        return ag4::copy_out(c.values.get_string(option), buf, buf_size, needed);
    });
}

ag4_status AG4_CALL ag4_config_set_log_callback(ag4_config* config, ag4_log_fn fn, void* user, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        ag4_config& c = require(config);
        std::lock_guard<std::mutex> lock(c.mutex);
        c.values.log = ag4::LogSink{fn, user};
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_config_load(ag4_config* config, const char* text_utf8, int32_t length, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        ag4_config& c = require(config);
        std::string_view text;
        if (text_utf8) {
            text = length < 0 ? std::string_view(text_utf8) : std::string_view(text_utf8, static_cast<size_t>(length));
        } else if (length > 0) {
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "text is null but length is not 0");
        }
        std::vector<std::string> warnings;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            warnings = ag4::load_text(c.values, text);
        }
        if (warnings.empty()) return AG4_OK;
        return ag4::report_warnings(err, std::move(warnings));
    });
}

ag4_status AG4_CALL ag4_config_save(const ag4_config* config, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        const ag4_config& c = require(config);
        std::string text;
        {
            std::lock_guard<std::mutex> lock(c.mutex);
            text = ag4::save_text(c.values);
        }
        return ag4::copy_out(text, buf, buf_size, needed);
    });
}

ag4_status AG4_CALL ag4_config_free(ag4_config* config) {
    delete config;
    return AG4_OK;
}

}  // extern "C"
