-- name: CreateDevice :one
INSERT INTO devices (user_id, name, platform, public_key, connect_code, allow_code_connect)
VALUES ($1, $2, $3, $4, $5, true)
RETURNING *;

-- name: ListDevicesByUser :many
SELECT * FROM devices
WHERE user_id = $1 AND revoked_at IS NULL
ORDER BY created_at, id;

-- name: GetDeviceForUser :one
SELECT * FROM devices WHERE id = $1 AND user_id = $2;

-- name: GetActiveDeviceByConnectCode :one
SELECT * FROM devices
WHERE connect_code = $1 AND revoked_at IS NULL
LIMIT 1;

-- name: GetActiveDeviceByID :one
SELECT * FROM devices
WHERE id = $1 AND revoked_at IS NULL
LIMIT 1;

-- name: GetActiveDeviceByPublicKey :one
SELECT * FROM devices
WHERE user_id = $1 AND public_key = $2 AND revoked_at IS NULL
LIMIT 1;

-- name: UpdateDeviceSeen :one
UPDATE devices
SET name = $3, last_seen_at = now()
WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL
RETURNING *;

-- name: TouchDeviceSeen :one
UPDATE devices
SET last_seen_at = now()
WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL
RETURNING id;

-- name: RotateDeviceConnectCode :one
UPDATE devices
SET connect_code = $3
WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL
RETURNING *;

-- name: SetDeviceAllowCodeConnect :one
UPDATE devices
SET allow_code_connect = $3
WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL
RETURNING *;

-- name: RevokeDevice :execrows
UPDATE devices
SET revoked_at = now(), connect_code = NULL
WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL;
