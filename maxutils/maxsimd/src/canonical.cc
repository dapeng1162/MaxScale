/*
 * Copyright (c) 2021 MariaDB Corporation Ab
 * Copyright (c) 2023 MariaDB plc, Finnish Branch
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2026-09-21
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#include <maxsimd/canonical.hh>
#include <maxbase/cpuinfo.hh>
#include "canonical_impl.hh"

#include <string>

namespace maxsimd
{

namespace
{
const maxbase::CpuInfo& cpu_info {maxbase::CpuInfo::instance()};
}

#if defined (__x86_64__)
std::string* get_canonical(std::string* pSql)
{
    if (cpu_info.has_avx2)
    {
        return simd256::get_canonical_impl(pSql, maxsimd::markers());
    }
    else
    {
        return generic::get_canonical_impl(pSql, maxsimd::markers());
    }
}
#else

std::string* get_canonical(std::string* pSql)
{
    return generic::get_canonical_impl(pSql, maxsimd::markers());
}

#endif

std::string canonical_args_to_sql(std::string_view canonical, const CanonicalArgs& args)
{
    if (args.empty())
    {
        return std::string(canonical);
    }

    // The question marks do not need to be taken into account so we can subtract the size of the arguments
    // from the canonical length to get it.
    size_t total_bytes =
        std::accumulate(args.begin(), args.end(), canonical.size() - args.size(), [](auto acc, auto& arg){
        return acc + arg.value.size();
    });

    std::string rval;
    rval.reserve(total_bytes);

    auto it_in = canonical.begin();

    for (const auto& arg : args)
    {
        auto it_arg = canonical.begin() + arg.pos;
        // Copy the constant part from the canonical
        rval.insert(rval.end(), it_in, it_arg);
        // Replace the question mark with the argument
        rval.append(arg.value);
        // Skip the question mark
        it_in = it_arg + 1;
    }

    if (it_in != canonical.end())
    {
        // Append the tail end of the canonical
        rval.insert(rval.end(), it_in, canonical.end());
    }

    mxb_assert_message(total_bytes == rval.size(),
                       "Expected %lu bytes but got %lu", total_bytes, rval.size());
    return rval;
}
}
