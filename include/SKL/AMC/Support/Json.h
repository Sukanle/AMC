/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#ifndef AMC_JSON_H
#define AMC_JSON_H

#include <list>
#include <string>
#include <string_view>
#include <memory>
#include <utility>
#include <vector>

#include "SKL/AMC/Export.h"
#include "ljson/json.h"

namespace skl::amc {

class SKL_AMC_API Json {
public:
    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    enum class Type {
        NULL_,
        BOOLEAN,
        NUMBER,
        STRING,
        ARRAY,
        OBJECT,
    };

    Json();
    Json(bool value);
    Json(double value);
    Json(int value);
    Json(long long value);
    Json(unsigned value);
    Json(const char *value);
    Json(std::string value);
    Json(const Json &other);
    Json(Json &&other) noexcept;
    Json &operator=(const Json &other);
    Json &operator=(Json &&other) noexcept;
    ~Json() = default;

    static Json object();
    static Json array();

    Type type() const;
    bool is_null() const;
    bool is_object() const;
    bool is_array() const;

    // Object access.
    Json &set(std::string key, Json value);
    const Json *find(std::string_view key) const;

    // Array access.
    void push_back(Json value);
    const Array &items() const;

    bool as_bool(bool fallback = false) const;
    double as_number(double fallback = 0) const;
    std::string as_string(std::string fallback = {}) const;

    std::string dump() const;
    std::string dump_pretty(unsigned indent = 2) const;

private:
    friend bool parse_json(std::string_view text, Json &value, std::string &error);
    struct Owner {
        json_object *root = nullptr;
        json_mem_t memory{};
        bool pooled = false;
        ~Owner();
    };

    Json(std::shared_ptr<Owner> owner, json_object *node);
    static Json from_owned(json_object *node);
    static Json from_pooled(std::shared_ptr<Owner> owner, json_object *node);
    static json_object *clone_node(const Json &value);
    void replace_root(json_object *node);
    void invalidate_cache() const;
    void populate_cache() const;

    std::shared_ptr<Owner> owner_;
    json_object *node_ = nullptr;
    mutable Array items_cache_;
    mutable bool cache_valid_ = false;
    // Each find() returns a snapshot copy. They live in a std::list so that a
    // returned pointer stays valid when more find() calls are made on the same
    // object (a std::vector would reallocate and dangle earlier results).
    // std::list, unlike std::deque, supports an incomplete element type, which
    // is required here because Json is still incomplete inside its own
    // definition.
    mutable std::list<Json> find_cache_;
};

SKL_AMC_API bool parse_json(std::string_view text, Json &value, std::string &error);

}   // namespace skl::amc

#endif
