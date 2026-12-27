-- name: CreateConnectSession :one
INSERT INTO connect_sessions (id, user_id, controller_device_id, host_device_id)
VALUES ($1, $2, $3, $4)
RETURNING *;

-- name: EndConnectSession :execrows
UPDATE connect_sessions
SET ended_at = now(), end_reason = $2
WHERE id = $1 AND ended_at IS NULL;

-- name: GetConnectSession :one
SELECT * FROM connect_sessions
WHERE id = $1;
