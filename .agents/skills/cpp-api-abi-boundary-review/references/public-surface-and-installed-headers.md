# Public Surface and Installed Headers

Load this file when the diff touches `include/maxscale/`, installed headers, or types that many modules consume.

## Review checks

- Did the public or widely consumed surface become larger?
- Did a signature, visible member set, or public type contract change unintentionally?
- Did an internal helper or dependency become visible through the header?
- Did a previously stable interface pick up new compile-time baggage?

## MaxScale fit

- `include/maxscale/` headers are the default high-risk API boundary.
- Router, filter, protocol, and monitor-facing public interfaces deserve stability bias even inside one repo.
