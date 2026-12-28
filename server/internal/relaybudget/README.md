# TURN ledger integration

`New(pool, accountID, billingAnchor)` uses `turnusage.Period` and validated
`turnusage.Load` in each transaction. All mutating operations serialize on the account's
`relay_budget_state` row, using the database clock after acquiring the lock.
Normal relay defaults to verified, enabled accounts unless explicitly disabled. The allowlist table stores overrides, not the full eligible population. Emergency grants remain opt-in.

Different users share that short lock; Cloudflare calls must remain outside it.

- `Reserve` counts issuance in flight against the 2 normal / 1 emergency slots.
  A live `(account_id, session_id)` retry returns the same random UUID token.
  Reservations expire after 60 seconds. Closed tokens cannot be revived.
- `Activate` must receive every successfully issued Cloudflare username. It
  rechecks policy and durably queues a late username on policy denial. On a
  healthy active token it replaces the username and immediately queues the old
  one, preserving the current application deadline. Repeating the same username
  does not change its expiry. Never store or pass passwords to this package.
- `Renew` alone extends application authorization, to at most 60 seconds from
  now, capped by the billing boundary, credential expiry, emergency expiry and
  outage's fixed 5-minute deadline. It cannot revive an expired authorization.
- `Check` is suitable for the 3-second server sweep. It never extends the stored
  deadline. A denial means immediate STOP; clients still enforce their own last
  delivered authorization deadline when signaling is unavailable.
- `Release` closes a token and atomically queues all its handles. It is
  idempotent. `Queue` records orphan handles after late issuance or failed
  activation. If any DB operation fails after issuance, retry `Queue` until it
  commits. The ledger does not contain an in-memory fallback.
- `Pending` also reaps expired/policy-invalid sessions, then leases up to 100 due
  handles for revocation. Send successful revocations to `Revoked`; failures or
  worker crashes retry automatically at 5/10/20/40/60-second intervals, at most
  20 attempts. Poll frequently; termination handles are immediately due. Expired
  handles remain in the ledger but stop retrying after their persisted 10-minute
  lifetime. This is a conservative retention bound starting at first recording,
  since this API receives no provider issuance timestamp. Issuers must use a CF
  TTL of 10 minutes and rotate before expiry.
- `Admin` requires a nonempty operator identity/reason and a target user UUID.
  Add/grant require an existing, email-verified, enabled account. Every valid
  admin request, including policy denial, records an audit in the same
  transaction. Invalid arguments return `ErrInvalid`; unauditable DB failures
  roll back. Authentication/authorization of the operator belongs to the CLI.
  Grant only works in the healthy emergency band. An active approval retry
  retains expiry; a new explicit grant after expiry/revoke gets a new 30 minutes.
  Revoke affects emergency sessions only; remove terminates only the user’s relay grants.
  List includes disabled entries and historical expiry/revocation fields.

Use `errors.Is(err, ErrDenied)` for policy rejection. Database errors are
distinct and provide no authorization. Neither an error nor a zero deadline is
permission to use TURN. Signaling owns session/peer authentication, capability
checks, generation changes, immediate STOP delivery, and authenticated user IDs.
Call `Release` on generation replacement, direct-path restoration, and teardown.

Tables are defined in `../store/migrations/00004_relay_budget.sql`:

- `relay_budget_state`: account, billing period, monotonic high-water and outage.
- `relay_budget_allowlist`: membership plus latest emergency approval clocks.
- `relay_budget_sessions`: token, account/session/user, period/mode, reservation
  and activation times, deadline, emergency expiry, current username, closure.
- `relay_budget_credentials`: all handles, optional token, creation/expiry,
  queue/retry clocks, attempt count and successful revocation timestamp.
- `relay_budget_audit`: request UUID, actor/action/target/reason, result,
  before/after JSON states and timestamp, scoped to the Cloudflare account.

Run unit checks with `go test -race ./internal/relaybudget` from `server`.
Opt-in integration tests use only `ANKIDESK_TEST_DATABASE_URL`, create a unique
schema per test, apply migrations 3/4 there with a minimal users fixture, and
drop only that schema. They exercise SQL, multi-instance slot contention,
issuance races, outage/recovery, policy thresholds, admin and audit atomicity,
credential rotation, orphan retries, expiry, and unreadable database state.

### Free-access abuse controls

After peer acceptance and **before** the first paid credential request, signaling
checks both verified accounts, independent signed device keys and active device
ownership; the ledger independently rechecks the initiating account. New starts
(including failed-direct retries and proxy requests) share Redis windows: 8 per
initiator, 12 per initiator public key, 40 per source IPv4/IPv6 /64, and 100
site-wide per minute. These provisional thresholds limit starts, not bytes or
normal renewals. Missing identity or unavailable counters deny new starts;
P2P and credential revocation remain available. No automatic account ban based
on shared networks, a key seen on multiple accounts or a client-supplied value.
Run `python3 scripts/relay-abuse-report.py` from the private checkout for an
aggregate 24-hour review. Check tests and deployment history before escalation.
A verified mailbox and possession of a device key are **not** proof of unique
human identity. Supplier traffic is account-wide, not a per-user byte meter.
