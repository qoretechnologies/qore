# Named-Connection File Locations (`conn://`)

Any place in the product that accepts a `FileLocationHandler` location string can name a **connection
plus a path** rather than a URL:

```
conn://<connection-name>/<path>[{<options>}]
```

This exists because a growing class of file stores — S3, Dropbox, Google Drive, OneDrive, SharePoint,
Google Cloud Storage — has **no URL-expressible file scheme at all**. Before this, a location string
could only reach systems whose access fits in a URL, which excluded every SaaS file service the product
integrates with.

Usage, options and the security controls are documented on
`FileLocationHandlerConnection` in `qlib/FileLocationHandler/`. This document records the resolution
architecture and the constraints that shaped it.

## The path belongs to the location; everything else belongs to the connection

The path is always relative to the connection's own base location. The connection owns the host, the
credentials and the root; the location string owns only the leaf. A leading slash does not make the
path absolute, and `..` segments that would escape the connection's base are rejected.

That asymmetry is the whole value of the scheme. It is what lets a location string be derived from
partner data, or stored in configuration, without carrying credentials or being able to redirect at the
host level.

## Resolution tiers

`FileLocationHandlerConnection` resolves the connection once, then dispatches through the first tier
that applies.

| Tier | Mechanism | Covers |
|---|---|---|
| **1a** | the connection returns a `ConnectionProvider::FileLocationRedirect` naming an existing scheme, and dispatch re-enters that scheme's handler | local filesystem, FTP, SFTP, plain HTTP |
| **1b** | the connection supplies a native handler object via `AbstractConnection::getFileLocationHandler()` | connections whose state is not URL-expressible |
| **2** | the app's declarative file API, dispatched through its data provider actions | every SaaS file service |
| **3** | none — `LOCATION-ERROR` naming the connection, its type and its app | anything else |

Tier 1a is deliberately first and deliberately cheap: redirecting into an existing handler reuses that
handler's blocking, streaming and polling implementations unchanged, rather than reimplementing them
behind a connection.

Tier 3 errors must use `getSafeUrl()`, never `getUrl()` — the failure path is exactly where a
credential-bearing URL would otherwise leak into a log.

## Tier 2: the declarative file API

An application declares how its **actions** map onto file semantics, and the handler drives them. No
per-app handler code is involved.

`DataProviderFileApiInfo` (in `qlib/DataProvider/DataProviderActionCatalog.qc`) names the read and
write actions, the options carrying the path and container, the response field holding the data, and
how to interpret it. `DataProviderActionCatalog::registerAppFileApi()` records it;
`getAppFileApi()` looks it up.

Two axes carry the variation that matters:

- **Read mode** — `DPFR_DATA` means the response field holds the data; `DPFR_URL` means it holds a URL
  to fetch, and the handler re-enters `FileLocationHandler` with it when `follow_url` is set. OneDrive
  and SharePoint are `DPFR_URL`; S3, Dropbox, Google Drive and Google Cloud Storage are `DPFR_DATA`.
- **Write format** — `DPFW_FILE` (a `FileDataType` hash), `DPFW_BASE64`, or `DPFW_RAW`.

Dispatch resolves the app from the connection, looks up the action in the catalog, walks to the child
provider named by the action's path, and issues one `doRequest()` with the path and container options
filled in.

Six modules register a file API today: `AwsS3DataProvider`, `DropboxDataProvider`,
`GoogleDriveDataProvider`, `OneDriveDataProvider`, `SharePointDataProvider` and
`GoogleCloudStorageDataProvider`. The local filesystem and FTP are reached through tier 1a instead,
since both already have a `FileLocationHandler` scheme of their own.

### The shared action vocabulary is a contract, not a convention

Tier 2 only works because the cloud-storage providers agree on action names. They converged on
`download-file` / `upload-file`, alongside `list-items`, `get-item`, `create-folder`, `delete-item`,
`copy-item`, `move-item` and `create-sharing-link`.

`GoogleCloudStorageDataProvider` uses `download-object`, which is correct — it is an object store, not
a file store — and is exactly why the mapping is *declared* per app rather than assumed. A new
cloud-storage provider should adopt the shared spelling unless its domain genuinely differs, and must
register its file API either way.

Related policies these modules apply uniformly, and a new one should too: binary in and binary out with
no base64 round-tripping in the transport layer; streaming as a first-class path (S3 multipart, Dropbox
upload sessions, Drive resumable upload); record-based listing with real server-side pagination rather
than capped list actions; `RestClientIo` throughout so non-blocking pollers work; allowed-values
callbacks for bucket, folder and file pickers; and change triggers as `DPAT_EVENT` watch providers.

## `FileLocationHandler` must not depend on `ConnectionProvider`

This is the constraint most likely to be violated by a well-meaning change.

`FileLocationHandler` is a leaf utility whose only dependency is `Util`, and it sits *below*
`ConnectionProvider` in practice — `RestClient` requires both, and `ConnectionProvider::HttpConnection`
resolves its `ssl_cert_path` / `ssl_key_path` options *through* `FileLocationHandler`. A hard
`%requires` edge would drag `DataProvider`, `AsyncSocketIo`, `reflection`, `ProviderIndexUtil` and
`Logger` into every consumer of a file location, and would turn any future
`ConnectionProvider` → `FileLocationHandler` edge into a genuine cycle.

So the handler is registered unconditionally for `conn` and `connection`, and resolves connections by
`load_module("ConnectionProvider")` plus a dynamic call on first use — the same idiom
`FileLocationHandlerSftp` uses for `ssh2`. A missing module becomes a clear `LOCATION-ERROR` instead of
a link-time cost for everyone.

The tier-2 hashdecl and registration API live in `DataProvider`, which `ConnectionProvider` already
re-exports, so app modules register without taking on a new dependency.

## Option validation had to become opt-out

`FileLocationHandler::getInfo()` validates the `{...}` options in a location against the option set
declared by the handler *for that scheme*. For `conn://` the pass-through options legitimately belong
to whatever target the connection resolves to — which is not known until after resolution.

`AbstractFileLocationHandler::selfValidatesOptions()` (default `False`) lets a handler take over:
`getInfo()` skips the unknown-option check, and the connection and data-provider handlers validate once,
precisely, against the resolved target. The error improves as a result, because it can name the actual
target scheme.

The alternative — having the connection handler declare the union of every registered handler's options
— was rejected: it makes the accepted option set depend on module load order, and produces error
messages that name nothing useful.

## Security

A named connection can reach any configured system, including internal ones, and location strings are
frequently derived from user or partner data. That is a real widening of what a location string can do.

`FileLocationHandler::setConnectionFilter()` and the `QORE_FILE_LOCATION_CONNECTIONS` environment
variable restrict which connections are reachable. A deployment that accepts externally-influenced
location strings should set one of them.

The path of a `conn://` location must not change the target of the connection. The target handlers
parse `<scheme>://<location>` with `parse_url()`, which takes a `:` followed later by an `@` for user
information even after the first `/` (the lenient parsing for passwords with `/`, qore#3457), so a
path could otherwise name another host, port or user information. Two layers prevent it:

- at the source, `HttpConnection` percent-encodes `@` in the path (`%40`, which the HTTP handler sends
  as given), and `FtpConnection` refuses a path with `@` (the FTP handler does not decode
  percent-encoding); without an `@` in the path, nothing in it can be taken for user information;
- in `FileLocationHandlerConnection::resolve()`, for every redirect, `checkRedirectTarget()` parses the
  final location as the handler does and compares host, port, user name and password with those of the
  connection's redirect for a plain path (`TargetReferencePath`); a mismatch raises `LOCATION-ERROR`
  without the location. Redirects whose locations name no host (`file`) are not checked. This also
  covers connection types outside this repository, and runs before the caller exemption
  (`FileLocationCallerExemption`) is granted.

The options in braces of a `conn://` location take precedence over the options that a tier 1a redirect
gives, except for the options that the redirect names in `FileLocationRedirect.fixed_opts`: a location
may repeat the connection's value but not change it, and giving a value where the connection has none is
a change too (`FileLocationHandlerConnection::passOptions()` compares the converted location value with
the connection's and raises `LOCATION-ERROR` without the value). The options of `secret_opts` (a subset
of `fixed_opts` whose value is secret) cannot be given with a value at all, with the same error, so that
an exact-match check cannot confirm a guessed secret. Every redirect fixes the options that decide where
the connection's requests and credentials go, the identity its client presents, how the server is
authenticated and how much of a response is received into memory:

|Connection|`fixed_opts`|`secret_opts`|Not fixed (handler options)|
|---|---|---|---|
|`FilesystemConnection`|none (the redirect gives no options; `readonly` is enforced before the redirect)|none|`encoding`, `max_file_len`, stream options, `append`, `file_permissions`|
|`FtpConnection`|`max_response_body_size`, `ssl_verify_cert`; credentials and host are in the redirect's location, which the path check protects|none|`encoding`, `encoding_errors`|
|`HttpConnection`|`HttpFileLocationFixedOptions`: `max_response_body_size`, `proxy`, `ssl_cert_data`, `ssl_cert_path`, `ssl_key_data`, `ssl_key_password`, `ssl_key_path`, `ssl_pinned_cert`, `ssl_verify_cert`|`HttpFileLocationSecretOptions`: `proxy`, `ssl_cert_path`, `ssl_key_data`, `ssl_key_password`, `ssl_key_path` (the paths name local files that an equality check would let a location confirm)|`connect_timeout`, `timeout`, `encoding`, `method`, `http_version` and the pass-through flags|

`HttpConnection` gives the credentials of its URL, or else those of its `username` and `password`
options, in the location's user information, as its own clients use them. `HttpConnection` and
`FtpConnection` refuse credentials that user information cannot carry unambiguously
(`AbstractConnection::checkFileLocationUserInfo()`: `:`, `@`, `/`, `?` or `#` in the user name, `@`, `/`, `?`
or `#` in the password), as the reference redirect would be parsed the same wrong way and the target check
could not catch it.

A read with a `method` option other than `GET` or `HEAD` can change data on the server, so `resolve()`
allows it only if the connection filter allows the connection for writing (it is treated as a write for
`FileLocationHandler::connectionAllowed()`; the request is still made as a read).

A handler bound to a client (`getHttpHandlerForClient()`, `getRestHandlerForClient()`, used by REST
connections as their native tier 1b handler) refuses location `headers` that name the target or carry
credentials (`HttpIoSupport::checkBoundHeaders()`: `Host`, `Authorization`, `Cookie`, `Forwarded`,
`X-Host`, `X-HTTP-Host-Override`, `X-Rewrite-URL`, `Proxy` (httpoxy), `Proxy-*`, `X-Forwarded*`,
`X-Original-*`, pseudo-headers, the client-address family `X-Real-IP`, `True-Client-IP`, `X-Client-IP`,
`X-Cluster-Client-IP`, `Client-IP`, `X-Originating-IP`, `X-ProxyUser-Ip`, `CF-Connecting-IP`,
`Fastly-Client-IP`, `X-Azure-ClientIP`, `X-Remote-*`, the path, scheme and proxy-control headers
`Front-End-Https`, `X-Url-Scheme`, `X-Scheme`, `X-Envoy-*` (Envoy trusts them from internal callers, and
some choose the upstream host), the identity family `Remote-*` (Authelia's `Remote-User`, `-Groups`,
`-Email`, `-Name`), `Sudo`, `X-Middleware-Subrequest`, `Impersonate-*`, `X-Auth-Request-*`, `X-WEBAUTH-*`,
`X-Authenticated-*`, `GAP-Auth` (oauth2-proxy), the identity proxy headers `X-authentik-*`, `X-Pomerium-*`,
`X-Amzn-OIDC-*`, `X-Goog-Authenticated-User-*`, `X-Goog-IAP-JWT-Assertion`, `X-MS-Client-Principal*`,
`Cf-Access-*` (also the `CF-Access-Client-Id`/`-Secret` service-token credentials), the Azure App Service
token store `X-MS-TOKEN-*`, the Kong consumer headers `X-Consumer-*`, `X-Credential-Identifier`,
`X-Anonymous-Consumer`, and the mTLS client-certificate headers `SSL-Client-*`, `X-SSL-Client-*`,
`X-SSL-Cert`, `X-Client-Cert`, `X-Client-Cert-*` (Google Cloud load balancers), `X-Amzn-Mtls-*` (AWS ALB),
`X-ARR-ClientCert` (they ride on the connection's credentials, so they could change the identity a request
acts as, not just swap in credentials the caller has), and names that are not HTTP tokens, checked before
lower-casing as `lwr()` folds some
non-ASCII letters and anchored with `\z` (a `$` also matches before a final newline); names are compared
case-insensitively with every non-alphanumeric character taken as `-`, as servers that map names to
variables can fold `_`, `.` and others, so `X.Forwarded.For` is refused like `X-Forwarded-For`; a `headers`
option that is not a hash raises `LOCATION-ERROR`), that frame the message, apply to the connection or route
it (`Transfer-Encoding`, `Content-Length`, `TE`, `Connection`, `Upgrade`, `Expect`, `Keep-Alive`,
`Trailer`, `Via`, `Max-Forwards`: the client frames requests on a shared connection and chooses the
proxy), or that
override the request method (`X-HTTP-Method-Override`, `X-HTTP-Method`, `X-Method-Override`: refused
rather than treated as a write method, as a server may honor them on any request). A deny-list
is used rather than an allow-list, as locations legitimately send application headers (`Accept`,
`Content-Type`, `If-Match`, API-specific headers) that no fixed list can enumerate. The list is
best-effort: it covers the common framing, routing, override, client-address and identity headers; a server
that trusts other custom headers for routing or authentication must not rely on it.

The client certificate and key files of an HTTP connection (`ssl_cert_path`, `ssl_key_path`) are read by
the target handler; an error that reads one is raised with its code and error number but without the path,
as the paths are secret options.

A new connection type with a redirect, or a new option of a target handler, must be checked against these
rules.

## Resource metadata

`getResourceFromLocation()` and `getResourcePollerForLocation()` resolve `conn://` locations through the
same tiers and return the resolved target's data and metadata, with the connection location as the
requested location: the resolved target location can carry credentials, so it is never reported. The
effective location is whatever the target observed (for example an absolute `file://` URI for a tier 1a
filesystem redirect); tier 1b handlers without resource support and tier 2 report none. See
`http-redirects-and-resource-metadata.md`.
