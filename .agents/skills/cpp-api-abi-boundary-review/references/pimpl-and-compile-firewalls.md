# pImpl and Compile Firewalls

Load this file when deciding whether the reviewed change should have isolated implementation churn better.

## Review checks

- Is the diff exposing private members or heavy dependencies that will likely churn again?
- Would a cheaper compile firewall solve the problem without forcing pImpl?
- Would pImpl actually reduce header instability, or just add indirection and allocation cost?

## Reporting guidance

- Recommend pImpl only when the reviewed change reveals a real surface-churn pattern.
- If a lighter isolation tactic is enough, prefer that recommendation.
