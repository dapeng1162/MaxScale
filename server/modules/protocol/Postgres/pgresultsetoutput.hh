#pragma once

#include <maxscale/buffer.hh>

class PgResultsetOutput
{
public:
    GWBUF route_buffer(GWBUF&& packets, bool enabled, bool reply_complete)
    {
        if (!enabled)
        {
            clear();
            return std::move(packets);
        }

        m_packets.merge_back(std::move(packets));

        if (!reply_complete)
        {
            return GWBUF();
        }

        auto routed = std::move(m_packets);
        m_packets.clear();
        return routed;
    }

    void clear()
    {
        m_packets.clear();
    }

private:
    GWBUF m_packets;
};
