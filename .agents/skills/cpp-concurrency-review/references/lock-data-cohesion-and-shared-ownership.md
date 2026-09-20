# Lock-Data Cohesion and Shared Ownership

Load this file when the diff changes guarded state layout or ownership shape.

## Review checks

- Is each shared datum still clearly associated with the lock or synchronization strategy that protects it?
- Did the change split related state across differently protected locations?
- Did `shared_ptr` or another shared-lifetime mechanism make mutation authority less clear?
- Can readers now access data without the lock that was intended to guard it?

## Red flags

- Protected data separated from the lock that conceptually owns it.
- Shared ownership added without a clear concurrency model.
- Mixed locked and unlocked access patterns becoming easier after the change.
