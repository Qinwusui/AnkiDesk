-- +goose Up
-- One atomic snapshot per Cloudflare account and billing cycle. The JSON
-- contains the independent daily observations, never tokens or peer data.
CREATE TABLE turn_usage_snapshots (
    account_id text NOT NULL,
    period_start timestamptz NOT NULL,
    snapshot jsonb NOT NULL,
    PRIMARY KEY (account_id, period_start)
);

-- +goose Down
DROP TABLE turn_usage_snapshots;
