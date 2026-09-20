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

#include "maxscale/instrumentation.hh"

namespace maxscale
{

Instrumentation* Instrumentation::get()
{
    static Instrumentation instance;
    return &instance;
}

bool Instrumentation::set(const std::string& name, const KnobValue& value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto [it, inserted] = m_knobs.insert_or_assign(name, value);
    return inserted;
}

const KnobValue* Instrumentation::get(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_knobs.find(name);
    if (it != m_knobs.end()) {
        return &it->second;
    }
    return nullptr;
}

bool Instrumentation::get_bool(const std::string& name, bool default_val) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_knobs.find(name);
    if (it != m_knobs.end()) {
        if (auto* val = std::get_if<bool>(&it->second)) {
            return *val;
        }
    }
    return default_val;
}

int64_t Instrumentation::get_int(const std::string& name, int64_t default_val) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_knobs.find(name);
    if (it != m_knobs.end()) {
        if (auto* val = std::get_if<int64_t>(&it->second)) {
            return *val;
        }
    }
    return default_val;
}

std::string Instrumentation::get_string(const std::string& name, const std::string& default_val) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_knobs.find(name);
    if (it != m_knobs.end()) {
        if (auto* val = std::get_if<std::string>(&it->second)) {
            return *val;
        }
    }
    return default_val;
}

bool Instrumentation::exists(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_knobs.count(name) > 0;
}

std::map<std::string, KnobValue> Instrumentation::get_all() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_knobs;
}

bool Instrumentation::remove(const std::string& name)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_knobs.erase(name) > 0;
}

void Instrumentation::clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_knobs.clear();
}

}  // namespace maxscale
