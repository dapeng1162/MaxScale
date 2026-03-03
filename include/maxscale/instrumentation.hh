/*
 * Copyright (c) 2026 MariaDB plc
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2027-04-10
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */
#pragma once

/** @file Instrumentation API for testing and debugging */

#include <maxscale/ccdefs.hh>

#include <map>
#include <mutex>
#include <string>
#include <variant>

namespace maxscale
{

/**
 * @brief Instrumentation knob value type
 *
 * Supports bool, int, and string values.
 */
using KnobValue = std::variant<bool, int64_t, std::string>;

/**
 * @brief Instrumentation knob manager
 *
 * Provides a mechanism to control debug/test behavior at runtime.
 * Only available in DEBUG builds (SS_DEBUG is defined).
 *
 * Example usage in code:
 * @code
 * #ifdef SS_DEBUG
 *     auto* inst = Instrumentation::get();
 *     if (inst->get_bool("knob_name", false)) {
 *         // Perform debug/test specific behavior
 *     }
 *     int delay_ms = inst->get_int("delay_ms", 0);
 *     std::string mode = inst->get_string("mode", "normal");
 * #endif
 * @endcode
 */
class Instrumentation
{
public:
    /**
     * @brief Get the singleton instance
     *
     * @return Pointer to the Instrumentation instance
     */
    static Instrumentation* get();

    /**
     * @brief Set a knob value
     *
     * @param name Knob name
     * @param value Knob value (bool, int, or string)
     * @return true if the knob was newly created, false if updated
     */
    bool set(const std::string& name, const KnobValue& value);

    /**
     * @brief Get a knob value
     *
     * @param name Knob name
     * @return Pointer to the value if exists, nullptr otherwise
     */
    const KnobValue* get(const std::string& name) const;

    /**
     * @brief Get knob value as bool
     *
     * @param name Knob name
     * @param default_val Default value if knob not found or not bool
     * @return bool value of the knob
     */
    bool get_bool(const std::string& name, bool default_val = false) const;

    /**
     * @brief Get knob value as int
     *
     * @param name Knob name
     * @param default_val Default value if knob not found or not int
     * @return int64_t value of the knob
     */
    int64_t get_int(const std::string& name, int64_t default_val = 0) const;

    /**
     * @brief Get knob value as string
     *
     * @param name Knob name
     * @param default_val Default value if knob not found or not string
     * @return string value of the knob
     */
    std::string get_string(const std::string& name, const std::string& default_val = "") const;

    /**
     * @brief Check if a knob exists
     *
     * @param name Knob name
     * @return true if the knob exists
     */
    bool exists(const std::string& name) const;

    /**
     * @brief Get all knobs
     *
     * @return Map of knob names to their values
     */
    std::map<std::string, KnobValue> get_all() const;

    /**
     * @brief Remove a knob
     *
     * @param name Knob name
     * @return true if knob existed and was removed, false otherwise
     */
    bool remove(const std::string& name);

    /**
     * @brief Clear all knobs
     */
    void clear();

private:
    Instrumentation() = default;
    ~Instrumentation() = default;
    Instrumentation(const Instrumentation&) = delete;
    Instrumentation& operator=(const Instrumentation&) = delete;

    mutable std::mutex m_mutex;
    std::map<std::string, KnobValue> m_knobs;
};

}  // namespace maxscale
