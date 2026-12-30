# OpenAPI 3 Schema Generation

This guide explains how to generate OpenAPI 3.0.3 schemas from Qore source code using the `OpenApi3` module and the `qore-openapi3-gen` command-line tool.

## Overview

The OpenAPI 3 schema generator allows you to document your REST APIs directly in your Qore source code using special `@SCHEMA` comment blocks. The generator parses these blocks and produces a complete OpenAPI 3.0.3 specification in YAML or JSON format.

OpenAPI input and output are versioned producer boundaries. Consumers must reject an unsupported
schema version and normalize each external shape once before downstream use. In particular, preserve
the distinction between absent members, empty maps/lists, and explicit null; do not infer semantics
from English descriptions; and convert finite values to a canonical choice record only where the
OpenAPI structure declares an enum or equivalent extension. A raw object with a member named `value`
remains a raw object. Round-trip fixtures for these cases must pass in normal, AST, and AOT modes.

When generated metadata feeds data-provider discovery, emit an exact app/action identity inventory
without materializing all action schemas. The inventory qualifies completeness; presentation
catalog traversal separately proves that every reachable user-visible nested label is catalogued.
See [data-provider-discovery-qualification.md](data-provider-discovery-qualification.md).

## @SCHEMA Block Format

Document REST endpoints using the `@SCHEMA` block format within Qore comments:

```qore
/** @REST GET /users/{id}
    @SCHEMA
    @summary Get user by ID
    @desc Retrieves a user record by their unique identifier.

    @params
    - id (int): The unique user identifier

    @return (hash<UserInfo>): user data
    - id (int): User ID
    - username (string): Username
    - email (string): Email address
    - created_at (date): Account creation date

    @error (404): User not found
    @error (401): Unauthorized

    @perms READ_USER
    @since 1.0.0
    @see updateUser, deleteUser
    @ENDSCHEMA
*/
hash<HttpHandlerResponseInfo> get(hash<auto> cx, *hash<auto> ah) {
    # Implementation
}
```

### Block Structure

| Tag | Description | Required |
|-----|-------------|----------|
| `@REST` | HTTP method and path (e.g., `GET /users/{id}`) | Yes |
| `@SCHEMA` | Marks the start of schema documentation | Yes |
| `@summary` | Brief one-line description | No |
| `@desc` | Detailed description (can be multi-line with `\` continuation) | No |
| `@params` | Parameter definitions | No |
| `@return` | Return type and field descriptions | No |
| `@status` | Explicit three-digit HTTP success status, from 200 through 399 | No |
| `@error` | Error response codes and descriptions, with an optional JSON body type and field lines | No |
| `@error_content` | Error body schema by HTTP status and media type | No |
| `@perms` | Required permissions | No |
| `@since` | Version when endpoint was added | No |
| `@see` | Related endpoints or references | No |
| `@examples` | Usage examples as a bullet list (output as `x-examples` extension) | No |
| `@note` | Behavioral notes/caveats (appended to description; multi-line with `\`) | No |
| `@x-ai-summary` | AI-specific summary override for embedding text (output as `x-ai-summary` extension) | No |
| `@x-ai-tool-name` | LLM-facing tool-name override for MCP/agent gateways (output as `x-ai-tool-name` extension) | No |
| `@content_type` | Response MIME type override (e.g., `application/x-yaml` for file downloads) | No |
| `@ENDSCHEMA` | Marks the end of schema documentation | Yes |

An endpoint can override its method’s default with `@status 202`, for example when a POST queues work.
A declared `@return` supplies the response schema. For 204, 205 or 304 the generator omits the body.
Redirects (300, 301, 302, 303, 307 and 308) publish a `Location` response header and omit the body.
An explicitly annotated HEAD response also omits its body. If `@error` names the same code, `@status` takes precedence.
Without `@status`, POST uses 201, DELETE without a declared return uses 204, and other operations use 200.

### Parameter Definitions

Parameters are defined in the `@params` section using the format:
```
- name (type): description
```

Parameter location is inferred from context:
- Parameters in the path (e.g., `{id}`) are path parameters for every HTTP method; the prefix `P` (`- P id (int): ...`)
  is optional
- The prefix `Q` (`- Q limit (*int): ...`) makes a query parameter and `H` (`- H X-Trace (*string): ...`) a header
  parameter, for every HTTP method; another capital letter before the name, or a prefix in a nested line, is refused
  with `OPENAPI3-SCHEMA-ERROR`
- Other parameters are query parameters for `GET` and fields of the request body otherwise

Examples:
```
@params
- id (int): User ID (path parameter if in URL)
- limit (*int): Maximum results to return (optional)
- offset (int): Pagination offset
- filter (*string): Optional search filter
```

### Type Specifications

The generator supports all Qore types:

| Qore Type | OpenAPI Type | Format |
|-----------|--------------|--------|
| `string` | string | - |
| `int` | integer | int64 |
| `float` | number | double |
| `bool` | boolean | - |
| `date` | string | date-time |
| `binary` | string | binary |
| `hash` | object | - |
| `hash<TypeName>` | $ref to schema | - |
| `hash TypeName` | $ref to schema | - |
| `list<T>` | array of T | - |
| `*type` | type (nullable) | - |

Both `hash<TypeName>` and the space-separated form `hash TypeName` are accepted
for named hash schemas. The space-separated form is the one produced by Qore
hashdecl reflection, so either works interchangeably.

### Return Type Definitions

Return types are declared with the format `(type): description`. **Both the
parentheses and the description are required** — including for named hash
types such as `hash<OrderResponse>` or `hash OrderResponse`. Omitting either
one causes the schema block to fail to parse: `parseReturnLine` falls back to
`any`, and a downstream doc filter that treats an unparseable declaration as
fatal throws `SCHEMA-ERROR: invalid schema type declaration`.

Specify return types with optional nested field descriptions:

```
@return (hash<OrderResponse>): the newly created order
- order_id (int): Unique order identifier
- items (list<hash<OrderItem>>): Order line items
- total (*float): Order total (nullable)
- status (string): Order status
```

Counter-examples that DO NOT parse:

```
@return hash<OrderResponse>                   # missing parentheses
@return (hash<OrderResponse>)                 # missing ": description"
@return (hash<OrderResponse>):                # empty description
```

#### Nested Hash Fields

When a return type field is itself a named hash, its sub-fields can be listed at
a deeper indentation level.  The hash field **must** use a named type
(`hash TypeName` or `hash<TypeName>`) — an anonymous `hash` without a type name
cannot have sub-fields:

```
@return (hash<OrderResponse>): the newly created order
- order_id (int): Unique order identifier
- billing (hash BillingInfo): Billing details
  - address (string): Street address
  - city (string): City
  - total (float): Billing total
- status (string): Order status
```

This defines `OrderResponse` with three top-level fields, where `billing` is a
nested `BillingInfo` object with its own three fields.  The sub-fields use two
additional spaces of indentation relative to their parent field.

If the return value is a primitive, the same format applies:

```
@return (string): a simple string response
@return (*hash<Response>): optional response (may be NOTHING)
@return (list<hash<UserInfo>>): list of users
```

### Error Response Definitions

Error responses are declared with `@error` using the format:
```
@error (NNN): description
```

The status code **must** be parenthesized and followed by a colon. A bare
`@error NNN description` declaration matches nothing in the parser and is
**silently dropped** — the error response never reaches the generated OpenAPI /
REST spec (and therefore never reaches REST clients or MCP tool gateways).
Whitespace around the code and colon is flexible:

```
@error (404): User not found
@error ( 409 ) : Email already in use
```

Multiple `@error` lines accumulate; each maps a status code to its description
in the operation's `responses` section.

Field lines under an `@error`, in the `@return` syntax (`- name (type): text`, `*type` for an
optional field, indentation for the fields of a nested named hash, `\` continuation), give the
`application/json` body of that error. A type after the status names the body's type: with field
lines, a named hash is registered as a component schema as for `@return`; without them, the type
is mapped as given (a named hash then refers to a component schema registered by other means).

```
@error (409): the workspace cannot be entered yet (a browser gets an HTML page instead)
- error (string): the machine-readable code
- error_description (string): what happened, in words
@error (404, hash<NotFoundError>): no such workspace
- error (string): the machine-readable code
```

Field lines are read until the next annotation. The tokenizer rejects a field line that does not
parse, field lines for a body type that is not a hash, an empty type, an `@error` for a status
that already has a body, and an `application/json` body given both on
the `@error` and with `@error_content`; `@error_content` gives the other media types of the
status. A repeated `@error` replaces the description of its status, and field lines under it give the
status its body. An
`@error` without a type or field lines publishes the default `{error, message}` body.

For a response with a specific body, declare the media type and one-line JSON OpenAPI Schema
Object alongside the error. The declarations can be in either order. Use a single token for the
media type and its parameters, for example `text/plain;charset=utf-8`. The tokenizer rejects
invalid JSON, a value other than an object, a body without a corresponding error description,
or duplicate media types for one status. Schema keywords and references can be validated when
loading the generated OpenAPI document. Without a declaration the generator publishes its
default JSON error object.

```
@error (409): Resource conflict
@error_content (409 application/json): {"type":"object","required":["reason"],"properties":{"reason":{"type":"string"}}}
@error_content (409 text/html): {"type":"string"}
```

## Command-Line Tool

### Basic Usage

```bash
qore-openapi3-gen [options] <source-files...>
```

### Options

| Option | Description |
|--------|-------------|
| `-o, --output=FILE` | Output file (default: stdout) |
| `-f, --format=FORMAT` | Output format: `yaml` or `json` (default: yaml) |
| `-t, --title=TITLE` | API title |
| `-V, --api-version=VER` | API version (default: 1.0.0) |
| `-d, --description=DESC` | API description |
| `-s, --server=URL` | Server URL (can be specified multiple times) |
| `-b, --base-path=PATH` | Base path prefix for all endpoints |
| `-v, --verbose` | Increase verbosity |
| `-h, --help` | Show help message |

### Examples

Generate schema from all REST handler classes:
```bash
qore-openapi3-gen -t "My API" -V "2.0.0" -o api.yaml src/*.qclass
```

Generate JSON with multiple servers:
```bash
qore-openapi3-gen \
    -t "Production API" \
    -V "1.0.0" \
    -f json \
    -s "https://api.example.com" \
    -s "https://staging.example.com" \
    -o api.json \
    src/handlers/*.qclass
```

Generate with base path:
```bash
qore-openapi3-gen \
    -t "User Service" \
    -b "/api/v2" \
    -o user-api.yaml \
    src/UserHandler.qclass
```

## Programmatic Usage

### Basic Example

```qore
%requires OpenApi3

# Create generator with API metadata
OpenApi3::OpenApi3SchemaGenerator gen({
    "title": "My REST API",
    "version": "1.0.0",
    "description": "API for managing resources",
});

# Parse source file
string content = ReadOnlyFile::readTextFile("src/MyHandler.qclass");
list<hash<OpenApi3::RestMethodInfo>> methods =
    OpenApi3::OpenApi3SchemaTokenizer::parseSourceContent(content);

# Add methods to generator
foreach hash<OpenApi3::RestMethodInfo> method in (methods) {
    gen.addMethod(method.path, method);
}

# Register custom types used in return values
gen.registerSchema("UserInfo", {
    "type": "object",
    "properties": {
        "id": {"type": "integer"},
        "username": {"type": "string"},
        "email": {"type": "string"},
    },
    "required": ("id", "username"),
});

# Add server definitions
gen.addServer({
    "url": "https://api.example.com",
    "description": "Production server",
});

# Generate output
string yaml = gen.toYaml();
print(yaml);
```

### Processing Multiple Files

```qore
%requires OpenApi3

OpenApi3::OpenApi3SchemaGenerator gen({
    "title": "Complete API",
    "version": "2.0.0",
});

# Process all handler files
list<string> files = glob("src/handlers/*.qclass");
foreach string filepath in (files) {
    string content = ReadOnlyFile::readTextFile(filepath);
    list<hash<OpenApi3::RestMethodInfo>> methods =
        OpenApi3::OpenApi3SchemaTokenizer::parseSourceContent(content);

    foreach hash<OpenApi3::RestMethodInfo> method in (methods) {
        gen.addMethod(method.path, method);
    }
}

# Write to file
File f();
f.open("api-spec.yaml", O_CREAT | O_WRONLY | O_TRUNC);
f.write(gen.toYaml());
f.close();
```

## Complete Source Code Example

Here's a complete example of a documented REST handler:

```qore
%requires RestHandler

/** @file UserHandler.qclass
    REST handler for user management operations
*/

class UserHandler inherits AbstractRestHandler {
    /** @REST GET /users
        @SCHEMA
        @summary List all users
        @desc Returns a paginated list of users with optional filtering.

        @params
        - limit (*int): Maximum number of results (default: 20, max: 100)
        - offset (*int): Pagination offset (default: 0)
        - status (*string): Filter by status (active, inactive, pending)

        @return (hash<UserListResponse>): paginated user list
        - users (list<hash<UserInfo>>): List of user objects
        - total (int): Total number of users matching filter
        - has_more (bool): Whether more results are available

        @error (401): Authentication required
        @perms LIST_USERS
        @since 1.0.0
        @ENDSCHEMA
    */
    hash<HttpHandlerResponseInfo> get(hash<auto> cx, *hash<auto> ah) {
        # Implementation
    }

    /** @REST POST /users
        @SCHEMA
        @summary Create a new user
        @desc Creates a new user account with the provided information.

        @params
        - username (string): Unique username (3-50 characters)
        - email (string): Valid email address
        - password (string): Password (min 8 characters)
        - role (*string): User role (default: "user")

        @return (hash<UserInfo>): the newly created user
        - id (int): Assigned user ID
        - username (string): Username
        - email (string): Email address
        - role (string): Assigned role
        - created_at (date): Creation timestamp

        @error (400): Invalid input data
        @error (409): Username or email already exists
        @perms CREATE_USER
        @since 1.0.0
        @ENDSCHEMA
    */
    hash<HttpHandlerResponseInfo> post(hash<auto> cx, *hash<auto> ah) {
        # Implementation
    }

    /** @REST GET /users/{id}
        @SCHEMA
        @summary Get user by ID
        @desc Retrieves detailed information about a specific user.

        @params
        - id (int): User ID

        @return (hash<UserInfo>): user details
        - id (int): User ID
        - username (string): Username
        - email (string): Email address
        - role (string): User role
        - created_at (date): Creation timestamp
        - last_login (*date): Last login timestamp

        @error (404): User not found
        @error (401): Authentication required
        @perms READ_USER
        @since 1.0.0
        @ENDSCHEMA
    */
    hash<HttpHandlerResponseInfo> getUser(hash<auto> cx, *hash<auto> ah) {
        # Implementation
    }

    /** @REST PUT /users/{id}
        @SCHEMA
        @summary Update user
        @desc Updates an existing user's information.

        @params
        - id (int): User ID
        - email (*string): New email address
        - role (*string): New role

        @return (hash<UserInfo>): the updated user
        - id (int): User ID
        - username (string): Username
        - email (string): Updated email
        - role (string): Updated role
        - updated_at (date): Update timestamp

        @error (404): User not found
        @error (400): Invalid input
        @error (409): Email already in use
        @perms UPDATE_USER
        @since 1.0.0
        @ENDSCHEMA
    */
    hash<HttpHandlerResponseInfo> putUser(hash<auto> cx, *hash<auto> ah) {
        # Implementation
    }

    /** @REST DELETE /users/{id}
        @SCHEMA
        @summary Delete user
        @desc Permanently deletes a user account.

        @params
        - id (int): User ID

        @return (hash<StatusResponse>): deletion status
        - success (bool): Whether deletion succeeded
        - message (string): Status message

        @error (404): User not found
        @error (403): Cannot delete admin users
        @perms DELETE_USER
        @since 1.0.0
        @ENDSCHEMA
    */
    hash<HttpHandlerResponseInfo> deleteUser(hash<auto> cx, *hash<auto> ah) {
        # Implementation
    }
}
```

Generate the schema:
```bash
qore-openapi3-gen -t "User Management API" -V "1.0.0" -o users-api.yaml UserHandler.qclass
```

## Generated Output Example

The above handler produces an OpenAPI 3.0.3 specification like:

```yaml
openapi: "3.0.3"
info:
  title: "User Management API"
  version: "1.0.0"
paths:
  /users:
    get:
      summary: "List all users"
      description: "Returns a paginated list of users with optional filtering."
      parameters:
        - name: limit
          in: query
          schema:
            type: integer
            nullable: true
          description: "Maximum number of results (default: 20, max: 100)"
        - name: offset
          in: query
          schema:
            type: integer
            nullable: true
          description: "Pagination offset (default: 0)"
      responses:
        "200":
          description: "Successful response"
          content:
            application/json:
              schema:
                $ref: "#/components/schemas/UserListResponse"
        "401":
          description: "Authentication required"
    post:
      summary: "Create a new user"
      # ... additional endpoints
  /users/{id}:
    get:
      summary: "Get user by ID"
      parameters:
        - name: id
          in: path
          required: true
          schema:
            type: integer
          description: "User ID"
      # ... responses
components:
  schemas:
    UserInfo:
      type: object
      properties:
        id:
          type: integer
        username:
          type: string
        email:
          type: string
        # ... additional properties
```

## Best Practices

1. **Document all public endpoints** - Include `@SCHEMA` blocks for every REST endpoint that should appear in the API documentation.

2. **Use descriptive summaries** - The `@summary` should be a concise one-liner; use `@desc` for detailed explanations.

3. **Define all parameters** - Document every parameter including optional ones (prefixed with `*`).

4. **Include error responses** - Use `@error` to document all possible error codes and their meanings.

5. **Register complex types** - When using `hash<TypeName>` return types, register the schema using `gen.registerSchema()`.

6. **Version your API** - Use `@since` to track when endpoints were introduced.

7. **Keep documentation in sync** - Update `@SCHEMA` blocks whenever you change endpoint behavior.

8. **Add usage examples** - Use `@examples` to provide concrete request examples that help
   both human readers and AI tools understand how to use the endpoint.

9. **Use notes for caveats** - Use `@note` for behavioral nuances, side effects, or edge
   cases that users should be aware of. Multiple `@note` blocks are supported.

10. **Use AI summary for embeddings** - If `@summary` is constrained by backward
    compatibility but doesn't provide good semantic signal for AI tool selection, add
    `@x-ai-summary` with a richer description optimized for embedding similarity search.

## Examples and Notes Tags

### @examples

Provide concrete usage examples as a bullet list. Output as the `x-examples` OpenAPI
extension on the operation:

```qore
/** @REST GET /services
    @SCHEMA
    @summary List services with runtime status, threads, and configuration

    @examples
    - GET /api/v9/services — list all services
    - GET /api/v9/services?status=loaded — only loaded/running services
    - GET /api/v9/services?search=http&limit=10 — search by name with pagination
    - GET /api/v9/services?details=true — include full metadata per service

    @ENDSCHEMA
*/
```

### @note

Add behavioral notes that are appended to the operation description. Supports multi-line
with backslash (`\`) continuation. Multiple `@note` blocks accumulate:

```qore
/** @REST PUT /services/{id}/enable
    @SCHEMA
    @summary Enable a service

    @note Enabling a service does not automatically load it. Use the load \
    action to also load the service into memory.
    @note This action is idempotent — enabling an already-enabled service returns success.

    @ENDSCHEMA
*/
```

### @x-ai-summary

Override the summary text used for AI embedding generation. The standard `@summary` appears
in human documentation; `@x-ai-summary` provides a richer description optimized for
semantic search without changing the public API docs:

```qore
/** @REST GET /system
    @SCHEMA
    @summary Returns system information

    @x-ai-summary Returns system health, cluster status, resource counts, \
    instance key, version, and node information for monitoring and diagnostics

    @ENDSCHEMA
*/
```

### @x-ai-tool-name

Override the LLM-facing tool name that MCP / agent gateways derive from the
operation.  An MCP gateway consuming the generated schema builds default tool
names from the HTTP verb + path — the
default transform produces readable names for most endpoints (`list-services`,
`create-apikeys`, `enable-services-by-id`) but some operations benefit from a
hand-picked alias: to resolve a name collision the default can't auto-fix, to
shorten an awkward multi-segment path, or to use a domain-specific verb that
reads more naturally than the HTTP method.

```qore
/** @REST PUT /workflows/{id_or_name}/orders/{id}/retry
    @SCHEMA
    @summary Retry a blocked workflow order

    @x-ai-tool-name retry-workflow-order

    @ENDSCHEMA
*/
```

The annotation is single-line (no backslash continuation) and the value is
passed through verbatim to the `x-ai-tool-name` extension on the operation.
Gateways fall back to the default transform when the annotation is absent.

### @content_type

Override the response MIME type for endpoints that return non-JSON content (e.g., file
downloads).  By default, the generator documents every response as `application/json` +
`application/yaml`.  When `@content_type` is set, it replaces the default pair with the
declared type.

This allows `getFile()` endpoints and release-creation actions to carry `@SCHEMA`
documentation and appear in the OpenAPI spec — and therefore in MCP tool catalogs — without
changing their actual response format.

```qore
/** @REST GET action=file
    @SCHEMA
    @summary Export AI collection as a YAML file
    @desc Returns the collection's metadata as a downloadable YAML file \
    suitable for archiving or deploying via oload.

    @content_type application/yaml
    @return (string): YAML file content

    @ENDSCHEMA
*/
```

For binary responses (e.g., compressed archives):

```qore
/** @REST POST action=createRelease
    @SCHEMA
    @summary Create a release package from selected interfaces
    @desc Creates a compressed TAR.BZ2 release file.

    @content_type application/x-bzip2
    @return (binary): compressed release archive

    @ENDSCHEMA
*/
```

@since OpenApi3 2.1
