# Operations guide

## Deploying a station

```bash
sudo useradd --system --home /var/lib/carrierwave --groups audio carrierwave
sudo mkdir -p /var/lib/carrierwave /var/log/carrierwave
sudo chown carrierwave:audio /var/lib/carrierwave /var/log/carrierwave

sudo -u carrierwave cw-cli init --station "Your FM" --preset stream \
     --database /var/lib/carrierwave/carrierwave.db

sudo systemctl enable --now cwd@"Your FM"
```

The systemd unit sets `LimitRTPRIO`, `LimitMEMLOCK` and a real-time I/O class.
Without those, the kernel will schedule background work over the audio thread
and the station will glitch under load. Do not remove them.

## Emergency fallback

Always give `cwd` a `--bed` file. It is the last line of defence: if the log is
empty and the library is unreachable, the bed plays. If the bed is also
unreachable, a quiet reference tone is generated instead — deliberately, because
a tone is audible to anyone monitoring and keeps downstream silence detectors
quiet, whereas true silence looks identical to a transmitter fault.

## Monitoring

`cw-cli status --station NAME` is the operator report. For automated monitoring,
query the database directly:

```sql
-- Anything critical in the last hour
SELECT occurred_utc, severity, source, message
  FROM health_event
 WHERE station_id = 1
   AND occurred_utc > datetime('now', '-1 hour')
   AND severity = 'critical';

-- Log depth: alert when this approaches zero
SELECT COUNT(*) FROM schedule_log
 WHERE station_id = 1 AND state = 'pending' AND scheduled_utc > datetime('now');

-- Streaming state per target
SELECT t.name, h.state, h.detail, h.observed_utc
  FROM stream_health h JOIN stream_target t ON t.id = h.target_id
 WHERE h.id IN (SELECT MAX(id) FROM stream_health GROUP BY target_id);
```

Alert on: any `critical` health event, pending log depth below two hours, and
any stream target not in state `connected` for more than five minutes.

## Routine maintenance

```bash
# Rebuild the log after a library or clockwheel change
cw-cli build-log --station "Your FM" --hours 48

# Analyse newly imported material
cw-cli analyse --station "Your FM" --limit 500

# Nightly: checkpoint, integrity check, compact
sqlite3 /var/lib/carrierwave/carrierwave.db \
    "PRAGMA wal_checkpoint(TRUNCATE); PRAGMA integrity_check; VACUUM;"
```

History grows without bound. Purge on a schedule that matches your regulator's
retention requirement — many jurisdictions require play logs to be kept for a
fixed period, so check before deleting anything.

## Loudness targets

`cw-cli init --preset` sets the station target and ceiling:

| Preset | Target | Ceiling | Use |
|---|---|---|---|
| `fm` | −14 LUFS | −1.0 dBTP | FM/analogue, ahead of an external processor |
| `dab` | −18 LUFS | −2.0 dBTP | DAB+/DVB, EBU R128 broadcast |
| `stream` | −16 LUFS | −1.0 dBTP | Internet radio |
| `podcast` | −16 LUFS | −1.0 dBTP | Speech-led on-demand |
| `flat` | — | — | Measurement only, no processing |

`cw-cli analyse` measures each item and stores the gain needed to reach the
station target, honouring the true-peak ceiling. The automation applies that
gain per item, so a 1970s master and a modern one sit at the same level with no
operator riding the fader.

## Troubleshooting

**Nothing plays.** Check `cw-cli log` — if entries show `unresolved`, the
clockwheel references a category with no legal items. Check `cw-cli status` for
category counts.

**Items are skipped.** Look for `warning` health events naming the path. The
scanner only imports WAV; anything else needs an FFmpeg-enabled build.

**A stream never connects.** Check `stream_health.detail`. A codec other than
`pcm` on a build without FFmpeg produces an explicit message naming the missing
component.

**The hour drifts.** `build-log` warns when planned duration deviates from
3600 s beyond tolerance. Either the clockwheel has too few or too many elements,
or the category durations are unrepresentative.
