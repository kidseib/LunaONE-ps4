# Alpha 11 console checklist - activation polling

Install `LunaONE-PS4-alpha.11.pkg`, run it on firmware 14.020.001 with the USB
stick inserted (the journal is mirrored as `ps4-runtime.log`). Compare
`LunaONE-PS4-alpha.11.pkg.sha256` with the release, and `build-commit.txt` with
the commit named there. Alpha 10's stall is the target: the code appeared,
Amazon said "Device connected", and no poll was ever sent.

## 1. Self-check names its lines

Press **Square** on the first screen, let it finish, and press **Circle**.

- `boot_env` must say `build=alpha.11`.
- Every verdict is now its own journal event (`event=selfcheck_auth_markets`,
  `event=selfcheck_clock_steady`, ...), never a bare `event=selfcheck`.
- Two new probes, both from one real one-second sleep through
  `WaitForPollTicks`:
  - `selfcheck_clock_steady` - `steady_ms=~1000 wall_s=1 expected_ms=1000`.
    If it fails with `steady_ms=0` while `wall_s=1`, the console's steady clock
    is frozen; if `steady_ms` is far from 1000 for `wall_s=1`, it runs at the
    wrong rate. Either explains Alpha 10's missed deadline.
  - `selfcheck_poll_pacing` - `seconds_seen=1 wall_s=1 tick_ms=100`. This uses
    the real sleeper, not the injected test sleeper; if `wall_s=0` the sleep is
    a no-op, and Alpha 11 must not be trusted even though it no longer reads a
    clock.
- `selfcheck_public_log_file` must now pass after a sign-in attempt. Alpha 10's
  `url=1` contradiction (HTTP detail carried `https://`, while the readable
  journal rejected every scheme) is fixed; if it still reports `url=1`, send
  that line before signing in. Send the full self-check block, including any
  line that still fails and its event name.

## 2. Polling starts with the code

Press **Cross** on the first screen and choose `United States (amazon.com)`.

At the moment the code is displayed, the journal must show, in this order and
within about a second:

```
event=device_code_loop ... first=immediate
event=device_code_poll_start attempt=1 remaining_s=600 host=api.amazon.com
event=device_code_poll attempt=1 outcome=Pending status=401 remaining_s=600
event=device_code_wait attempt=1 delay_s=3 remaining_s=600
```

Then a new `device_code_poll_start` every few seconds (Amazon's interval is 3 s
in the US) until approval. If Amazon answers `slow_down`, the next
`device_code_wait` is longer and the loop retries instead of failing. The
screen must count up `Checking approval - N s elapsed, attempt K` and count the
minutes down during the wait. While a request is in flight it can pause for up
to the poll timeout (5 s connect / 10 s total, then a retry); a pause longer
than that is a bug. On PS4 each auth line must carry its `detail=` fields (the
`auth` category is now persisted); a bare `event=device_code_poll` means the
logging policy regressed.

## 3. Approval and catalog

Enter the code at the shown URL and approve the device. The next polls must
record `outcome=Success`, then:

```
event=device_signin_saved market=com
event=account_signin_start market=com
event=account_signin_ok
event=catalog_received games=N
```

The catalog must appear without restarting. If `games=0`, the account has no
Luna entitlement in that country; try the country picker before reporting a
bug.

## 4. Cancel and expiry

Repeat section 2 and press **Circle** while the code is visible. The journal
must end with `device_code_cancelled` and `device_signin_failed`, the app must
return to the picker without ending, and no later `device_code_poll` may appear
for that attempt. A code left untouched must end with `device_code_expired`;
no poll may start after the lifetime budget is used up (tick waits plus wall
time spent in requests).

## 5. Report

Send `ps4-runtime.log`, the exact package name, its SHA-256 and the
`build-commit.txt` contents. State whether the failure (if any) is in the
self-check, the polling window, approval, or the catalog. No authentication or
gameplay success is claimed until this checklist runs on a console.
