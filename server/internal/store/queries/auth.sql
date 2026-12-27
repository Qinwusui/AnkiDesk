-- name: DeleteEmailTokensByPurpose :exec
DELETE FROM email_tokens
WHERE user_id = $1 AND purpose = $2;

-- name: CreateEmailToken :one
INSERT INTO email_tokens (user_id, purpose, token_hash, expires_at)
VALUES ($1, $2, $3, $4)
RETURNING *;

-- name: ConsumeEmailToken :one
UPDATE email_tokens
SET used_at = now()
WHERE token_hash = $1 AND purpose = $2 AND used_at IS NULL AND expires_at > now()
RETURNING user_id;

-- name: CreateRefreshToken :one
INSERT INTO refresh_tokens (user_id, device_id, family_id, token_hash, expires_at)
VALUES ($1, $2, $3, $4, $5)
RETURNING *;

-- name: BindRefreshTokenDevice :exec
UPDATE refresh_tokens
SET device_id = $2
WHERE family_id = $1 AND user_id = $3 AND revoked_at IS NULL;

-- name: GetRefreshTokenByHash :one
SELECT * FROM refresh_tokens WHERE token_hash = $1;

-- name: MarkRefreshTokenRotated :execrows
UPDATE refresh_tokens
SET rotated_at = now()
WHERE id = $1 AND rotated_at IS NULL AND revoked_at IS NULL AND expires_at > now();

-- name: RevokeRefreshTokenFamily :execrows
UPDATE refresh_tokens
SET revoked_at = now()
WHERE family_id = $1 AND revoked_at IS NULL;

-- name: RevokeRefreshTokensByDevice :execrows
UPDATE refresh_tokens
SET revoked_at = now()
WHERE device_id = $1 AND user_id = $2 AND revoked_at IS NULL;

-- name: CreateAuditEvent :exec
INSERT INTO audit_events (user_id, device_id, type, ip, meta)
VALUES ($1, $2, $3, $4, $5);
