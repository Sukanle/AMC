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
// abix-conformance: run one Lua script under the L0 Default and L1 Meta
// boundary layers and require byte-identical observable behaviour.
//
// This turns "is the ABIX boundary layer semantically transparent?" into an
// automatically checked proposition (plan AI-P3): the same standard Lua runs
// unchanged; only the dispatch backend differs.
#include "Aue/Aue.h"

#include <stdio.h>
#include <string>

#include <format>
#include <print>

namespace {

std::string g_output;

bool rawget_is_function(lua_State *state, const char *key) {
    lua_getglobal(state, "counter");
    lua_pushstring(state, key);
    lua_rawget(state, -2);
    const bool result = lua_isfunction(state, -1) != 0;
    lua_pop(state, 2);
    return result;
}

bool check_dispatch(lua_State *state, skl::aue::Level level, std::string &error) {
    if (level == skl::aue::Level::L0) {
        if (!rawget_is_function(state, "new")) {
            error = "L0 did not eagerly bind functions";
            return false;
        }
        return true;
    }
    if (rawget_is_function(state, "new")) {
        error = std::string(skl::aue::level_name(level)) + " bound functions eagerly instead of using __index";
        return false;
    }
    lua_getglobal(state, "counter");
    lua_getfield(state, -1, "new");
    const bool resolved = lua_isfunction(state, -1) != 0;
    lua_pop(state, 2);
    if (!resolved) {
        error = std::string(skl::aue::level_name(level)) + " __index did not resolve the function";
        return false;
    }
    if (level == skl::aue::Level::L2) {
        // L2 deliberately does not memoize: every access crosses native
        // dispatch, so a rawget must still see no function.
        if (rawget_is_function(state, "new")) {
            error = "L2 memoized the resolved function instead of using native dispatch";
            return false;
        }
        return true;
    }
    if (!rawget_is_function(state, "new")) {
        error = "L1 did not memoize the resolved function";
        return false;
    }
    return true;
}

int capture_print(lua_State *state) {
    const int count = lua_gettop(state);
    for (int i = 1; i <= count; ++i) {
        if (i > 1) g_output += '\t';
        size_t length = 0;
        const char *text = luaL_tolstring(state, i, &length);
        g_output.append(text, length);
        lua_pop(state, 1);   // luaL_tolstring pushes the string
    }
    g_output += '\n';
    return 0;
}

bool run_layer(const std::string &script, skl::aue::Level requested, skl::aue::Level &selected, std::string &output,
    std::string &error) {
    lua_State *state = luaL_newstate();
    if (state == nullptr) {
        error = "cannot create Lua state";
        return false;
    }
    luaL_openlibs(state);
    skl::aue::register_counter_types(state);

    lua_pushcfunction(state, capture_print);
    lua_setglobal(state, "print");

    selected = skl::aue::register_layer(state, skl::aue::counter_contract(), requested);
    lua_setglobal(state, "counter");

    // Prove the layers really differ in dispatch, not just in output:
    //  - L0 stores "new" eagerly, so rawget already sees a function.
    //  - L1 stores nothing; the first access goes through __index and is then
    //    memoized on the module table.
    if (!check_dispatch(state, selected, error)) {
        lua_close(state);
        return false;
    }

    g_output.clear();
    const int status = luaL_dofile(state, script.c_str());
    if (status != LUA_OK) {
        const char *message = lua_tostring(state, -1);
        error = message != nullptr ? message : "unknown Lua error";
        lua_close(state);
        return false;
    }
    output = g_output;
    lua_close(state);
    return true;
}

}   // namespace

int main(int argc, char **argv) {
    const char *script = nullptr;
    auto requested = skl::aue::compiled_level;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--requested" && i + 1 < argc) {
            const std::string value = argv[++i];
            if (value == "l0")
                requested = skl::aue::Level::L0;
            else if (value == "l1")
                requested = skl::aue::Level::L1;
            else if (value == "l2")
                requested = skl::aue::Level::L2;
            else {
                std::print(stderr, "abix-conformance: unknown level '{}'\n", value);
                return 2;
            }
        } else if (script == nullptr) {
            script = argv[i];
        } else {
            std::print(stderr, "usage: abix-conformance <script.lua> [--requested l0|l1|l2]\n");
            return 2;
        }
    }
    if (script == nullptr) {
        std::print(stderr, "usage: abix-conformance <script.lua> [--requested l0|l1|l2]\n");
        return 2;
    }

    auto golden_level = skl::aue::Level::L0;
    auto selected = skl::aue::Level::L0;
    std::string golden;
    std::string actual;
    std::string error;
    if (!run_layer(script, skl::aue::Level::L0, golden_level, golden, error)) {
        std::print(stderr, "abix-conformance: L0 failed: {}\n", error);
        return 1;
    }
    if (!run_layer(script, requested, selected, actual, error)) {
        std::print(stderr, "abix-conformance: {} failed: {}\n", skl::aue::level_name(requested), error);
        return 1;
    }
    if (golden != actual) {
        std::print(stderr, "abix-conformance: L0 != {}\n--- L0 ---\n{}--- {} ---\n{}", skl::aue::level_name(selected),
            golden, skl::aue::level_name(selected), actual);
        return 1;
    }
    std::print("abix-conformance: l0 == {} (requested={} selected={}{}) ({} bytes)\n{}", skl::aue::level_name(selected),
        skl::aue::level_name(requested), skl::aue::level_name(selected), selected != requested ? ", degraded" : "",
        golden.size(), golden.c_str());
    return 0;
}
