-- +goose Up
-- Every ledger operation locks this account row before reading policy or slots.
CREATE TABLE relay_budget_state (
    account_id text PRIMARY KEY,
    period_start timestamptz NOT NULL,
    period_end timestamptz NOT NULL,
    high_water_bytes bigint NOT NULL DEFAULT 0 CHECK (high_water_bytes >= 0),
    outage_since timestamptz
);

CREATE TABLE relay_budget_allowlist (
    account_id text NOT NULL,
    user_id uuid NOT NULL REFERENCES users(id),
    enabled boolean NOT NULL DEFAULT true,
    emergency_period_start timestamptz,
    emergency_approved_at timestamptz,
    emergency_expires_at timestamptz,
    emergency_revoked_at timestamptz,
    PRIMARY KEY (account_id, user_id)
);

CREATE TABLE relay_budget_sessions (
    token uuid PRIMARY KEY,
    account_id text NOT NULL,
    session_id text NOT NULL,
    user_id uuid NOT NULL REFERENCES users(id),
    period_start timestamptz NOT NULL,
    mode text NOT NULL CHECK (mode IN ('normal', 'emergency')),
    reserved_at timestamptz NOT NULL,
    activated_at timestamptz,
    deadline timestamptz NOT NULL,
    emergency_expires_at timestamptz,
    username text,
    closed_at timestamptz,
    close_reason text
);
CREATE UNIQUE INDEX relay_budget_sessions_live_sid ON relay_budget_sessions(account_id, session_id) WHERE closed_at IS NULL;
CREATE INDEX relay_budget_sessions_live_user ON relay_budget_sessions(account_id, user_id) WHERE closed_at IS NULL;

-- No passwords. Keep all rotation handles, including failed/late issuance.
-- expiry starts when first recorded; idempotent queueing never moves it.
CREATE TABLE relay_budget_credentials (
    account_id text NOT NULL,
    username text NOT NULL,
    token uuid REFERENCES relay_budget_sessions(token),
    created_at timestamptz NOT NULL,
    expires_at timestamptz NOT NULL,
    queued_at timestamptz,
    next_attempt_at timestamptz NOT NULL,
    attempts integer NOT NULL DEFAULT 0 CHECK (attempts >= 0),
    revoked_at timestamptz,
    PRIMARY KEY (account_id, username)
);
CREATE INDEX relay_budget_credentials_pending ON relay_budget_credentials(account_id, next_attempt_at) WHERE queued_at IS NOT NULL AND revoked_at IS NULL;

CREATE TABLE relay_budget_audit (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    account_id text NOT NULL,
    request_id uuid NOT NULL,
    actor text NOT NULL,
    action text NOT NULL CHECK (action IN ('add', 'remove', 'grant', 'revoke')),
    user_id uuid NOT NULL,
    reason text NOT NULL,
    result text NOT NULL,
    before_state jsonb NOT NULL,
    after_state jsonb NOT NULL,
    created_at timestamptz NOT NULL
);
CREATE INDEX relay_budget_audit_account ON relay_budget_audit(account_id, created_at DESC);

-- +goose Down
DROP TABLE relay_budget_audit;
DROP TABLE relay_budget_credentials;
DROP TABLE relay_budget_sessions;
DROP TABLE relay_budget_allowlist;
DROP TABLE relay_budget_state;
