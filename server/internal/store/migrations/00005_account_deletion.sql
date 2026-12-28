-- +goose Up
-- Independent purpose: neither signup codes nor password reset links can delete accounts.
CREATE TABLE account_deletion_requests (
    user_id uuid PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    token_hash bytea NOT NULL UNIQUE,
    expires_at timestamptz NOT NULL
);

-- +goose Down
DROP TABLE account_deletion_requests;
