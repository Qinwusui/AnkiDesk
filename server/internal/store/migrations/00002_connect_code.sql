-- +goose Up
ALTER TABLE devices
    ADD COLUMN connect_code char(9),
    ADD COLUMN allow_code_connect boolean NOT NULL DEFAULT true;

-- +goose StatementBegin
DO $$
DECLARE
    rec record;
    candidate char(9);
BEGIN
    FOR rec IN SELECT id FROM devices WHERE revoked_at IS NULL AND connect_code IS NULL LOOP
        LOOP
            candidate := lpad((100000000 + floor(random() * 900000000))::bigint::text, 9, '0');
            EXIT WHEN NOT EXISTS (
                SELECT 1 FROM devices WHERE connect_code = candidate AND revoked_at IS NULL
            );
        END LOOP;
        UPDATE devices SET connect_code = candidate WHERE id = rec.id;
    END LOOP;
END $$;
-- +goose StatementEnd

CREATE UNIQUE INDEX devices_active_connect_code_idx
    ON devices (connect_code)
    WHERE revoked_at IS NULL AND connect_code IS NOT NULL;

-- +goose Down
DROP INDEX IF EXISTS devices_active_connect_code_idx;
ALTER TABLE devices
    DROP COLUMN IF EXISTS allow_code_connect,
    DROP COLUMN IF EXISTS connect_code;
