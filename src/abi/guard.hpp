// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "abi/error.hpp"

#include <ag4/ag4.h>

#include <cstdint>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {

// Thrown inside the library to leave an operation with a defined status.  Never crosses the C ABI: guard() catches it.
class Failure : public std::exception {
public:
    Failure(ag4_status status, std::string message, int64_t position = -1, std::string structure_path = {})
        : status_(status), message_(std::move(message)), position_(position), path_(std::move(structure_path)) {}

    const char* what() const noexcept override { return message_.c_str(); }
    ag4_status status() const noexcept { return status_; }
    int64_t position() const noexcept { return position_; }
    const std::string& structure_path() const noexcept { return path_; }

private:
    ag4_status status_;
    std::string message_;
    int64_t position_;
    std::string path_;
};

// Stores an error object in *err if the caller asked for one.  Never throws: if the object cannot be allocated, *err stays null and
// the status alone is returned.
inline ag4_status report(ag4_error** err, ag4_status status, const char* message, int64_t position = -1,
                         const std::string* structure_path = nullptr) noexcept {
    if (err) {
        try {
            auto e = std::make_unique<ag4_error>();
            e->status = status;
            e->message = message;
            e->file_position = position;
            if (structure_path) e->structure_path = *structure_path;
            *err = e.release();
        } catch (...) {
            *err = nullptr;
        }
    }
    return status;
}

// A success with warnings: stores an error object (status OkWithWarnings, the warnings) if the caller asked for one.  Never throws.
inline ag4_status report_warnings(ag4_error** err, std::vector<std::string> warnings) noexcept {
    if (err) {
        try {
            auto e = std::make_unique<ag4_error>();
            e->status = AG4_OK_WITH_WARNINGS;
            e->warnings = std::move(warnings);
            *err = e.release();
        } catch (...) {
            *err = nullptr;
        }
    }
    return AG4_OK_WITH_WARNINGS;
}

// The exception boundary of every exported function: runs `body` (returns an ag4_status) and turns any exception into a status.
template <class F>
ag4_status guard(ag4_error** err, F&& body) noexcept {
    if (err) *err = nullptr;
    try {
        return body();
    } catch (const Failure& f) {
        return report(err, f.status(), f.what(), f.position(), &f.structure_path());
    } catch (const std::bad_alloc&) {
        return report(err, AG4_OUT_OF_MEMORY, "out of memory");
    } catch (const std::exception& x) {
        return report(err, AG4_INTERNAL, x.what());
    } catch (...) {
        return report(err, AG4_INTERNAL, "unknown exception");
    }
}

}  // namespace ag4
