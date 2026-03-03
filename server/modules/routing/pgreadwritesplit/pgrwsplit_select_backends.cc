/*
 * Copyright (c) 2024 MariaDB plc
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

#include "pgreadwritesplit.hh"
#include "pgrwsplitsession.hh"

#include <maxscale/log.hh>

using namespace pgrwsplit;

namespace
{

template<class Score>
PgBackend* best_score(const std::vector<PgBackend*>& candidates, Score server_score)
{
    if (candidates.empty())
    {
        return nullptr;
    }
    else if (candidates.size() == 1)
    {
        return candidates.front();
    }

    mxb_assert(candidates.size() > 1);
    auto it = candidates.begin();
    auto min = server_score(*it);
    PgBackend* best = *it;
    ++it;

    do
    {
        PgBackend* b = *it++;
        auto score = server_score(b);

        if (min > score)
        {
            min = score;
            best = b;
        }
    }
    while (it != candidates.end());

    return best;
}

}

/** Compare number of connections established by this router */
PgBackend* pgrwsplit::backend_cmp_router_conn(const std::vector<PgBackend*>& candidates)
{
    auto server_score = [](PgBackend* b) {
        return b->target()->stats().n_current_conns();
    };

    return best_score(candidates, server_score);
}

/** Compare number of current operations in backend servers */
PgBackend* pgrwsplit::backend_cmp_current_load(const std::vector<PgBackend*>& candidates)
{
    auto server_score = [](PgBackend* b) {
        return b->target()->stats().n_current_ops();
    };

    return best_score(candidates, server_score);
}
