# Amazon device identity audit (Alpha 11)

Scope: the requests LunaONE makes to Amazon during activation, and whether the
identity they present is an authorization method Amazon or Luna supports for
this app.

## What the app sends

- `POST https://api.amazon.<tld>/auth/create/codepair` with a random 40-hex
  device serial, `device_type=A2CZJZGLK2JJVM`, `domain=Device`, a 600-second
  code and a 5-character public code.
- `POST https://api.amazon.<tld>/auth/register` with that code pair, followed by
  the real `www.amazon.<tld>/code` approval page in a browser or phone.
- A mobile Safari user agent, `app_name=Audible`, `app_version=3.56.2`,
  `software_version`, the `amzn_audible_ios` sign-in page parameters and an
  Audible device model on the requests that carry them; the same profile is
  used for token refresh and deregistration. This is more than a device-type
  label: the HTTP surface presents as another publisher's iOS app.

`A2CZJZGLK2JJVM` is the device type of the **Audible for iPhone** client, and
the hardware activation page consequently shows "Audible for iPhone" and
"Device connected". This identity is inherited from the upstream LunaNX code;
Alpha 11 did not add or broaden it.

## Is it legitimately compatible with Luna?

**No, not in the supported sense.** There is no public Luna or Amazon API that
issues a third-party PS4 client its own device type or OAuth client. The flow is
Amazon's undocumented device authorization endpoint, and the app presents
itself as a different publisher's iOS client, including its app name, version
and sign-in page identity. That is client impersonation, even though the
account holder approves the device on Amazon's own page.

This is a product decision, not a defect Alpha 11 can fix in code: removing the
identity without an authorization method issued to LunaONE would leave no
working sign-in at all. The release notes therefore call the flow unofficial
and the final report must state that no supported alternative was found.

What is genuine:

- The user authenticates on Amazon's page; LunaONE never sees the password.
- No access control is bypassed: without approval, registration returns 401 and
  no token is issued.
- TLS is verified with the bundled trust store; no interception or pinning
  bypass was added.
- The returned refresh token and cookies are used only for the account's own
  Luna/Audible requests.

What is not:

- Amazon has not endorsed this client, its device type or its traffic.
- The device identity belongs to Audible's app, not to LunaONE.
- Amazon can change or block the endpoint at any time, and the terms of the
  service may prohibit this use.

## Decision for Alpha 11

The activation stall was a scheduling defect, not an authorization defect, so
the device identity was left unchanged: changing it without a supported
alternative would break the one flow that can complete, and inventing another
client's identity would repeat the same problem. A legitimate deployment needs
an authorization method issued to LunaONE by Amazon/Luna (partner device type,
Login with Amazon client, or a documented device-code client). Until then this
flow must be described as unofficial, never as approved or supported by Amazon
or Luna.

## Token handling, as validated here

- The refresh token, cookies, serial and customer name are written to the app's
  private home (`amazon_device.json`). On PS4 that directory is created `0700`,
  owned by the current user, and the check is repeated and repaired at every
  start (`PreparePs4Storage`). The file itself inherits the process umask; the
  platform offers no keychain or encrypted store to this app.
- No code, token, cookie or credential is written to the journal. The auth
  tests assert that their own `device_code_*` and related journal lines never
  contain the test token, cookie or code; the HTTP client and self-check log
  formats were inspected, not exercised end to end on a console.
- Logs are written to `/data/lunaone-public/ps4-runtime.log` and mirrored to
  USB for diagnosis; they contain market, host, status, attempt and timing only.
- This is private-directory storage, not encryption at rest. Treat a copied
  console backup as credentials.
