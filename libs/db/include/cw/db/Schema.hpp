// CarrierWave Database - schema definition and forward-only migrations
#pragma once

#include <string_view>
#include <vector>

namespace cw::db::schema {

/// Ordered list of migrations. Never edit an entry that has shipped - append.
/// `PRAGMA user_version` holds the number of migrations already applied.
inline const std::vector<std::string_view>& migrations() {
    static const std::vector<std::string_view> list = {

        // ---- 1: stations, users, security -----------------------------------
        R"SQL(
        CREATE TABLE station (
            id              INTEGER PRIMARY KEY,
            name            TEXT    NOT NULL UNIQUE,
            slogan          TEXT    NOT NULL DEFAULT '',
            timezone        TEXT    NOT NULL DEFAULT 'UTC',
            target_lufs     REAL    NOT NULL DEFAULT -16.0,
            ceiling_dbtp    REAL    NOT NULL DEFAULT -1.0,
            processor_preset TEXT   NOT NULL DEFAULT 'Internet Radio',
            active          INTEGER NOT NULL DEFAULT 1,
            created_utc     TEXT    NOT NULL DEFAULT (datetime('now'))
        );

        CREATE TABLE app_user (
            id              INTEGER PRIMARY KEY,
            username        TEXT    NOT NULL UNIQUE,
            display_name    TEXT    NOT NULL DEFAULT '',
            password_hash   TEXT    NOT NULL,
            password_salt   TEXT    NOT NULL,
            iterations      INTEGER NOT NULL DEFAULT 210000,
            role            TEXT    NOT NULL DEFAULT 'presenter',
            enabled         INTEGER NOT NULL DEFAULT 1,
            last_login_utc  TEXT,
            created_utc     TEXT    NOT NULL DEFAULT (datetime('now'))
        );

        CREATE TABLE permission (
            user_id         INTEGER NOT NULL REFERENCES app_user(id) ON DELETE CASCADE,
            station_id      INTEGER REFERENCES station(id) ON DELETE CASCADE,
            capability      TEXT    NOT NULL,
            PRIMARY KEY (user_id, station_id, capability)
        );

        CREATE TABLE audit_log (
            id              INTEGER PRIMARY KEY,
            occurred_utc    TEXT    NOT NULL DEFAULT (datetime('now')),
            user_id         INTEGER REFERENCES app_user(id) ON DELETE SET NULL,
            station_id      INTEGER REFERENCES station(id) ON DELETE SET NULL,
            category        TEXT    NOT NULL,
            action          TEXT    NOT NULL,
            detail          TEXT    NOT NULL DEFAULT '',
            source_host     TEXT    NOT NULL DEFAULT ''
        );
        CREATE INDEX idx_audit_time ON audit_log(occurred_utc DESC);

        CREATE TABLE secure_setting (
            key             TEXT PRIMARY KEY,
            nonce           BLOB NOT NULL,
            ciphertext      BLOB NOT NULL,
            tag             BLOB NOT NULL,
            updated_utc     TEXT NOT NULL DEFAULT (datetime('now'))
        );

        CREATE TABLE setting (
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            key             TEXT    NOT NULL,
            value           TEXT    NOT NULL,
            PRIMARY KEY (station_id, key)
        );
        )SQL",

        // ---- 2: media library, categories, rotation -------------------------
        R"SQL(
        CREATE TABLE category (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            code            TEXT    NOT NULL,
            name            TEXT    NOT NULL,
            colour          TEXT    NOT NULL DEFAULT '#4C8DFF',
            kind            TEXT    NOT NULL DEFAULT 'music',
            min_rest_minutes    INTEGER NOT NULL DEFAULT 90,
            min_artist_rest_min INTEGER NOT NULL DEFAULT 45,
            min_title_rest_min  INTEGER NOT NULL DEFAULT 240,
            rotation_weight REAL    NOT NULL DEFAULT 1.0,
            UNIQUE (station_id, code)
        );

        CREATE TABLE media_item (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            category_id     INTEGER REFERENCES category(id) ON DELETE SET NULL,
            path            TEXT    NOT NULL,
            title           TEXT    NOT NULL DEFAULT '',
            artist          TEXT    NOT NULL DEFAULT '',
            album           TEXT    NOT NULL DEFAULT '',
            year            INTEGER,
            isrc            TEXT,
            duration_ms     INTEGER NOT NULL DEFAULT 0,
            intro_ms        INTEGER NOT NULL DEFAULT 0,
            outro_ms        INTEGER NOT NULL DEFAULT 0,
            hook_start_ms   INTEGER NOT NULL DEFAULT 0,
            cue_in_ms       INTEGER NOT NULL DEFAULT 0,
            cue_out_ms      INTEGER NOT NULL DEFAULT 0,
            fade_in_ms      INTEGER NOT NULL DEFAULT 0,
            fade_out_ms     INTEGER NOT NULL DEFAULT 0,
            bpm             REAL    NOT NULL DEFAULT 0.0,
            music_key       TEXT    NOT NULL DEFAULT '',
            energy          REAL    NOT NULL DEFAULT 0.5,
            mood            TEXT    NOT NULL DEFAULT '',
            gain_db         REAL    NOT NULL DEFAULT 0.0,
            loudness_lufs   REAL,
            true_peak_dbtp  REAL,
            fingerprint     TEXT,
            sample_rate     INTEGER NOT NULL DEFAULT 0,
            channels        INTEGER NOT NULL DEFAULT 2,
            enabled         INTEGER NOT NULL DEFAULT 1,
            play_count      INTEGER NOT NULL DEFAULT 0,
            last_played_utc TEXT,
            start_date      TEXT,
            end_date        TEXT,
            added_utc       TEXT    NOT NULL DEFAULT (datetime('now')),
            UNIQUE (station_id, path)
        );
        CREATE INDEX idx_media_category ON media_item(station_id, category_id, enabled);
        CREATE INDEX idx_media_artist   ON media_item(station_id, artist);
        CREATE INDEX idx_media_lastplay ON media_item(station_id, last_played_utc);

        CREATE VIRTUAL TABLE media_search USING fts5(
            title, artist, album, mood,
            content='media_item', content_rowid='id', tokenize='unicode61'
        );

        CREATE TRIGGER media_ai AFTER INSERT ON media_item BEGIN
            INSERT INTO media_search(rowid, title, artist, album, mood)
            VALUES (new.id, new.title, new.artist, new.album, new.mood);
        END;
        CREATE TRIGGER media_ad AFTER DELETE ON media_item BEGIN
            INSERT INTO media_search(media_search, rowid, title, artist, album, mood)
            VALUES ('delete', old.id, old.title, old.artist, old.album, old.mood);
        END;
        CREATE TRIGGER media_au AFTER UPDATE ON media_item BEGIN
            INSERT INTO media_search(media_search, rowid, title, artist, album, mood)
            VALUES ('delete', old.id, old.title, old.artist, old.album, old.mood);
            INSERT INTO media_search(rowid, title, artist, album, mood)
            VALUES (new.id, new.title, new.artist, new.album, new.mood);
        END;

        CREATE TABLE play_history (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            media_id        INTEGER REFERENCES media_item(id) ON DELETE SET NULL,
            started_utc     TEXT    NOT NULL,
            ended_utc       TEXT,
            duration_ms     INTEGER NOT NULL DEFAULT 0,
            title           TEXT    NOT NULL DEFAULT '',
            artist          TEXT    NOT NULL DEFAULT '',
            source          TEXT    NOT NULL DEFAULT 'automation',
            loudness_lufs   REAL
        );
        CREATE INDEX idx_history_time   ON play_history(station_id, started_utc DESC);
        CREATE INDEX idx_history_media  ON play_history(media_id, started_utc DESC);
        )SQL",

        // ---- 3: clockwheels, scheduling, traffic ----------------------------
        R"SQL(
        CREATE TABLE clockwheel (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            description     TEXT    NOT NULL DEFAULT '',
            UNIQUE (station_id, name)
        );

        CREATE TABLE clockwheel_slot (
            id              INTEGER PRIMARY KEY,
            clockwheel_id   INTEGER NOT NULL REFERENCES clockwheel(id) ON DELETE CASCADE,
            position        INTEGER NOT NULL,
            element_type    TEXT    NOT NULL,   -- category | jingle | news | commercial | voicetrack | fixed
            category_id     INTEGER REFERENCES category(id) ON DELETE SET NULL,
            media_id        INTEGER REFERENCES media_item(id) ON DELETE SET NULL,
            offset_seconds  INTEGER NOT NULL DEFAULT -1,  -- -1 = sequential, else fixed time
            duration_hint_ms INTEGER NOT NULL DEFAULT 0,
            hard_time       INTEGER NOT NULL DEFAULT 0,
            note            TEXT    NOT NULL DEFAULT '',
            UNIQUE (clockwheel_id, position)
        );

        CREATE TABLE clock_assignment (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            clockwheel_id   INTEGER NOT NULL REFERENCES clockwheel(id) ON DELETE CASCADE,
            weekday         INTEGER NOT NULL,   -- 0 = Monday
            hour            INTEGER NOT NULL,
            UNIQUE (station_id, weekday, hour)
        );

        CREATE TABLE schedule_log (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            scheduled_utc   TEXT    NOT NULL,
            position        INTEGER NOT NULL,
            element_type    TEXT    NOT NULL,
            media_id        INTEGER REFERENCES media_item(id) ON DELETE SET NULL,
            duration_ms     INTEGER NOT NULL DEFAULT 0,
            hard_time       INTEGER NOT NULL DEFAULT 0,
            state           TEXT    NOT NULL DEFAULT 'pending',
            played_utc      TEXT,
            note            TEXT    NOT NULL DEFAULT ''
        );
        CREATE INDEX idx_log_time ON schedule_log(station_id, scheduled_utc);

        CREATE TABLE advertiser (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            contact         TEXT    NOT NULL DEFAULT '',
            UNIQUE (station_id, name)
        );

        CREATE TABLE campaign (
            id              INTEGER PRIMARY KEY,
            advertiser_id   INTEGER NOT NULL REFERENCES advertiser(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            media_id        INTEGER REFERENCES media_item(id) ON DELETE SET NULL,
            start_date      TEXT    NOT NULL,
            end_date        TEXT    NOT NULL,
            spots_per_day   INTEGER NOT NULL DEFAULT 0,
            daypart_start   INTEGER NOT NULL DEFAULT 0,
            daypart_end     INTEGER NOT NULL DEFAULT 24,
            priority        INTEGER NOT NULL DEFAULT 100,
            separation_min  INTEGER NOT NULL DEFAULT 30,
            active          INTEGER NOT NULL DEFAULT 1
        );

        CREATE TABLE spot_log (
            id              INTEGER PRIMARY KEY,
            campaign_id     INTEGER NOT NULL REFERENCES campaign(id) ON DELETE CASCADE,
            scheduled_utc   TEXT    NOT NULL,
            played_utc      TEXT,
            state           TEXT    NOT NULL DEFAULT 'scheduled',
            break_id        INTEGER
        );
        CREATE INDEX idx_spot_time ON spot_log(campaign_id, scheduled_utc);
        )SQL",

        // ---- 4: cartwall, streaming, monitoring, recordings ------------------
        R"SQL(
        CREATE TABLE cart_page (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            position        INTEGER NOT NULL DEFAULT 0
        );

        CREATE TABLE cart_button (
            id              INTEGER PRIMARY KEY,
            page_id         INTEGER NOT NULL REFERENCES cart_page(id) ON DELETE CASCADE,
            slot            INTEGER NOT NULL,
            media_id        INTEGER REFERENCES media_item(id) ON DELETE SET NULL,
            label           TEXT    NOT NULL DEFAULT '',
            colour          TEXT    NOT NULL DEFAULT '#2F80ED',
            play_mode       TEXT    NOT NULL DEFAULT 'oneshot', -- oneshot | loop | hold | toggle
            gain_db         REAL    NOT NULL DEFAULT 0.0,
            hotkey          TEXT    NOT NULL DEFAULT '',
            midi_note       INTEGER NOT NULL DEFAULT -1,
            UNIQUE (page_id, slot)
        );

        CREATE TABLE stream_target (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            protocol        TEXT    NOT NULL,   -- icecast | shoutcast | rtmp | rtmps | srt | hls | mpegts | rtp
            host            TEXT    NOT NULL DEFAULT '',
            port            INTEGER NOT NULL DEFAULT 8000,
            mount           TEXT    NOT NULL DEFAULT '/stream',
            username        TEXT    NOT NULL DEFAULT 'source',
            credential_key  TEXT    NOT NULL DEFAULT '',
            codec           TEXT    NOT NULL DEFAULT 'mp3',
            bitrate_kbps    INTEGER NOT NULL DEFAULT 128,
            sample_rate     INTEGER NOT NULL DEFAULT 44100,
            channels        INTEGER NOT NULL DEFAULT 2,
            processor_preset TEXT   NOT NULL DEFAULT '',
            public_listing  INTEGER NOT NULL DEFAULT 1,
            genre           TEXT    NOT NULL DEFAULT '',
            website         TEXT    NOT NULL DEFAULT '',
            enabled         INTEGER NOT NULL DEFAULT 1,
            reconnect_ms    INTEGER NOT NULL DEFAULT 5000,
            UNIQUE (station_id, name)
        );

        CREATE TABLE stream_health (
            id              INTEGER PRIMARY KEY,
            target_id       INTEGER NOT NULL REFERENCES stream_target(id) ON DELETE CASCADE,
            observed_utc    TEXT    NOT NULL DEFAULT (datetime('now')),
            state           TEXT    NOT NULL,
            listeners       INTEGER NOT NULL DEFAULT 0,
            bytes_sent      INTEGER NOT NULL DEFAULT 0,
            dropped_frames  INTEGER NOT NULL DEFAULT 0,
            latency_ms      INTEGER NOT NULL DEFAULT 0,
            detail          TEXT    NOT NULL DEFAULT ''
        );
        CREATE INDEX idx_health_time ON stream_health(target_id, observed_utc DESC);

        CREATE TABLE recording (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            kind            TEXT    NOT NULL,  -- aircheck | podcast | voicetrack | archive
            path            TEXT    NOT NULL,
            started_utc     TEXT    NOT NULL,
            ended_utc       TEXT,
            duration_ms     INTEGER NOT NULL DEFAULT 0,
            presenter       TEXT    NOT NULL DEFAULT '',
            notes           TEXT    NOT NULL DEFAULT '',
            retention_days  INTEGER NOT NULL DEFAULT 90
        );
        CREATE INDEX idx_recording_time ON recording(station_id, started_utc DESC);

        CREATE TABLE health_event (
            id              INTEGER PRIMARY KEY,
            station_id      INTEGER NOT NULL REFERENCES station(id) ON DELETE CASCADE,
            occurred_utc    TEXT    NOT NULL DEFAULT (datetime('now')),
            severity        TEXT    NOT NULL,
            source          TEXT    NOT NULL,
            message         TEXT    NOT NULL,
            acknowledged    INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX idx_health_event_time ON health_event(station_id, occurred_utc DESC);

        CREATE TABLE workspace_layout (
            id              INTEGER PRIMARY KEY,
            user_id         INTEGER REFERENCES app_user(id) ON DELETE CASCADE,
            station_id      INTEGER REFERENCES station(id) ON DELETE CASCADE,
            name            TEXT    NOT NULL,
            payload         TEXT    NOT NULL,
            is_default      INTEGER NOT NULL DEFAULT 0
        );
        )SQL"
    };
    return list;
}

} // namespace cw::db::schema
