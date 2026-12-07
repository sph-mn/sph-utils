# permissions

Establish and maintain filesystem ownership and permissions using declarative JSON permission sheets.

`permissions` is a native Unix utility. It reads permission sheets from standard input and applies their declarations directly to existing filesystem objects. Policies can be stored, versioned, composed and reapplied independently of the current filesystem state.

The implementation targets C17 and POSIX.1-2008. It does not generate scripts, invoke external utilities or require a language runtime. Linux, the BSD variants and macOS are intended platforms; platform compatibility has not yet been verified by builds and tests.

## Usage

```sh
permissions < host.acs
```

Compose common, platform-specific and host-specific policies in order:

```sh
cat common.acs arch.acs host.acs | permissions
```

To enforce the underlying declarations without honoring exceptions:

```sh
cat common.acs arch.acs host.acs | permissions --no-exceptions
```

Run the program with the privileges necessary to inspect, traverse and modify the selected filesystem objects. Changing ownership to arbitrary users generally requires elevated privileges.

The program modifies the filesystem directly. It does not produce an executable script or a preview of the intended changes. Successful execution produces no standard output. Errors are reported on standard error; a nonzero exit status indicates failure. Execution is not transactional: changes made before an error remain in effect.

## Permission sheets

A permission sheet is a complete JSON array of rules. The `.acs` extension is a convention, not a requirement.

```json
[
  [
    "/home/nonroot",
    {
      "owner": "nonroot",
      "group": "nonroot",
      "file_permissions": "rw",
      "directory_permissions": "rwx",
      "recursive": true
    },
    [
      "**/exe",
      {
        "file_permissions": "rwx",
        "recursive": true
      }
    ]
  ]
]
```

This establishes ownership, mode `600` for non-directories and mode `700` for directories under `/home/nonroot`. It then assigns mode `700` to non-directories selected by the `**/exe` rule or contained in its matched directories.

Standard input accepts zero or more complete sheets concatenated directly, with or without intervening JSON whitespace. Each sheet is independently valid JSON. The combined input is a sequence of JSON documents, not necessarily a single JSON document. Empty sheets contribute no rules.

Rules are evaluated in input order. Sheet boundaries have no effect on declaration precedence or exception scope.

## Rules

```text
[selector, declaration?, nested_rule...]
```

A rule consists of a selector, an optional declaration object and zero or more nested rules. A rule without a declaration groups nested rules under a common selector.

A selector is a string or an array of strings. Relative nested selectors extend the parent selector. Absolute selectors replace the parent selector. Selector lists expand independently, and nested rules are evaluated for each parent selector. Top-level relative selectors are relative to the working directory.

An enclosing declaration is applied before its nested declarations. Nested rules do not inherit declaration properties. Later assignments may override earlier assignments to the same filesystem object. Unspecified properties are not assigned.

For example:

```json
[
  [
    "/srv",
    ["http", {"owner": "http", "recursive": true}],
    ["git", {"owner": "git", "recursive": true}]
  ]
]
```

## Selectors

Selectors use Unix pathname patterns. Ordinary patterns are expanded using POSIX `glob()`. The characters `*`, `?` and bracket expressions match within path components. A complete `**` component matches zero or more path components, including hidden directory components.

```json
[
  [
    "/home/nonroot/**/exe/*",
    {"file_permissions": "rwx"}
  ]
]
```

This selects immediate non-hidden children of paths named `exe` at any depth, including `/home/nonroot/exe`. With `file_permissions` alone, only non-directories are assigned modes. Ordinary wildcard components do not match a leading dot unless the pattern explicitly matches it.

Recursive selection starts at the pathname pattern preceding the first `**`. It searches the resulting filesystem regions using a component-wise matcher. Recursive selection determines which paths match; the `recursive` declaration determines whether an assignment extends to descendants of matched paths. These are independent operations.

Selectors are pathname patterns, not shell expressions. Spaces and shell metacharacters such as dollar signs and semicolons do not require shell quoting inside JSON strings. Shell substitutions and expansions other than pathname matching are not performed. Pattern metacharacters can be escaped using the pattern's backslash syntax, with backslashes themselves escaped in JSON strings.

Selectors and exception scopes must use lexical paths without `..` components or trailing slashes, except for `/`. Strings must not contain NUL characters. Use unique declaration keys, documented property types and valid permission strings. These are input contract requirements, not a promise of comprehensive schema validation.

Unmatched selectors have no effect. Ordinary glob expansion may also omit inaccessible paths; a successful exit does not establish that inaccessible paths were inspected.

## Declarations

All declaration properties are optional:

- `owner`: owning user, specified by account name.
- `group`: owning group, specified by group name.
- `permissions`: default permission mode for files and directories.
- `file_permissions`: mode for non-directories, overriding `permissions` for those objects.
- `directory_permissions`: mode for directories, overriding `permissions` for directories.
- `recursive`: boolean extending the declaration to the descendants of selected paths; defaults to false.
- `exception`: exception to structurally enclosing declarations.

Owner and group may be assigned independently. Omitting either leaves that ownership property unassigned. User and group names are resolved on the system executing the sheet.

A file permission declaration applies to non-directories, not exclusively regular files. This includes other filesystem object types, subject to the operating system's permission semantics and the symbolic-link exclusion described below.

### Permission notation

Permission strings contain up to three comma-separated parts for owner, group and other, respectively. Within each part, `r`, `w` and `x` designate read, write and execute permissions. Missing parts are empty. An empty string assigns no ordinary permission bits.

The assigned mode is absolute, not additive. Bits absent from the applicable permission string are cleared unless excepted.

When assigning directory modes, read permission implies execute permission. This allows traversal of directories that can be read. Explicit execute permission is preserved for both files and directories.

Examples:

- `"r"`: mode `400` for files and `500` for directories.
- `"rw"`: mode `600` for files and `700` for directories.
- `"rw,r,r"`: mode `644` for files and `755` for directories.
- `"rwx,rx,rx"`: mode `755` for both files and directories.
- `",,x"`: mode `001` for files and directories.

If no applicable mode is specified, the program does not perform an explicit mode assignment. Mode assignments clear setuid, setgid and sticky bits. The format does not express assignments to those special bits. Ownership changes may independently affect permission bits or other filesystem attributes according to operating system semantics.

## Exceptions

An exception limits the authority of structurally enclosing declarations. Its scope consists of the selected paths, including descendants when `recursive` is true. It does not constrain a declaration on the same rule or independently declared rules, even if they select overlapping paths.

```json
[
  [
    "/home/nonroot",
    {
      "owner": "nonroot",
      "group": "nonroot",
      "file_permissions": "rw",
      "directory_permissions": "rwx",
      "recursive": true
    },
    [
      "personal/projects",
      {
        "exception": {"file_permissions": "x,,"},
        "recursive": true
      }
    ],
    [
      "independent",
      {
        "exception": true,
        "recursive": true
      }
    ]
  ]
]
```

An exception object uses the ownership and permission property names of a declaration:

- `owner: true` preserves the owning user.
- `group: true` preserves the owning group.
- Permission strings specify masks of ordinary permission bits to preserve, using the same default and override relationships as ordinary declarations.

Directory read-to-execute normalization does not apply to exception masks. An exception for read permission preserves read permission only.

In the example, files under `personal/projects` retain their existing owner execute bit. All other ordinary permission bits remain subject to the enclosing declaration. Their resulting ordinary modes are `600` or `700`. Ownership is still enforced. The enclosing declaration makes no ownership or mode assignments under `independent`.

Multiple applicable exception masks combine by union. An exception of `true` preserves every property; an absent or false exception has no effect. A full mode mask suppresses the corresponding mode assignment, including any clearing of special permission bits by that assignment. Partial mode masks preserve only the specified ordinary bits.

Exceptions are evaluated before the affected assignments. Fully excepted recursive subtrees can be skipped for an enclosing declaration. An explicitly declared nested operation can still target such a subtree.

Exceptions match lexical pathnames, not the underlying identity of filesystem objects. Different pathnames referring to the same inode, for example through hard links, may therefore have interacting policies.

The `--no-exceptions` option disregards every exception in the input while retaining ordinary declarations and their order. This enables an intentional reset to the underlying policy. Such a reset can destroy permission information that cannot subsequently be reconstructed from the sheets.

## Filesystem semantics

Recursive traversal does not follow symbolic links encountered as filesystem objects. Symbolic links are also excluded from direct nonrecursive assignments. To establish attributes of a linked object, select its actual storage path. Symbolic links in intermediate components of selector paths are not a containment boundary.

Recursive traversal does not descend into directories on another device relative to the traversal root. A mount-point directory itself can still be modified. A separately selected traversal root can reside on another filesystem.

Within a traversal, directory changes are applied after processing descendants. This reduces interference with traversal from restrictive ownership and mode changes. It does not make initially inaccessible directories accessible, nor guarantee that subsequent independent rules can traverse directories modified by earlier rules.

The executor parses the input into an in-memory policy before applying it. It inspects filesystem metadata, resolves account identities as needed and avoids mutation calls when the inspected attributes already satisfy the applicable assignments. Overlapping declarations remain ordered operations rather than being merged into one global final-state computation.

Permission sheets and selected filesystem regions must be trusted. The program does not provide transactional execution or race-free enforcement against concurrent adversarial filesystem modification. In particular, lexical exception scopes and directory-relative system calls are not equivalent to a filesystem sandbox.

The utility manages traditional Unix owner, group and mode attributes. It does not specify ACLs, extended attributes, file capabilities, mandatory access-control labels, filesystem flags or platform-specific security policy. Ownership and mode changes can have effects on such attributes according to the host filesystem and operating system.

## Rationale

### Permissions as persistent system state

Unix filesystem permissions describe access to objects rather than the intended policy for a system. The filesystem records which user owns a file and which permissions are currently assigned, but generally does not record why those values are correct or what they should become after an unintended modification.

As a result, inspecting current permissions cannot reliably reconstruct their intended state. A file that is executable may be a program, an accidentally executable data file or a file with deliberately exceptional requirements. The mode alone does not distinguish these cases.

Permissions are as much a part of system configuration as the contents of configuration files. They should be representable independently of the filesystem state they describe. A permission sheet supplies this representation, making the policy inspectable, versionable and repeatably applicable.

### Creation and maintenance are separate problems

`umask` influences permissions when objects are created. Package managers can establish and verify attributes of objects they manage. Access-control lists express additional access relationships on existing objects. `chmod` and `chown` provide the underlying mutation operations. Declarative facilities such as systemd-tmpfiles and configuration management systems can also establish filesystem attributes.

These mechanisms have overlapping but different scopes. Arbitrary user data, local software, service directories, restored backups and system configuration repositories may fall outside package-managed state or an existing declarative framework. Their contents can originate from different tools and can change independently of the system configuration.

A permission sheet describes the required attributes of existing objects regardless of how they were created. It is not a replacement for creation-time controls or a continuous access-control monitor. It is a small, independent means of reestablishing a specified state whenever necessary.

### Absolute assignments and ordered composition

An absolute assignment establishes a known mode independently of its previous value. Merely adding required bits leaves all other bits unconstrained; merely removing forbidden bits leaves required bits potentially absent. Both are useful operations, but neither generally establishes a complete intended permission mode.

Recursive absolute assignments provide a compact way to establish a baseline. Narrower declarations can subsequently assign different values where the policy requires them. This avoids enumerating every file and allows newly created files to be brought into conformity by reapplying the same sheets.

Recursive selectors express recurring structural conventions without coupling the policy to every current pathname. For example, executable directories can be identified by a known name wherever they occur in a selected region. Such a convention is itself a policy decision: a directory's name is not evidence that every file in it is intended to be executable.

Ordered composition permits common, platform and host policies to remain independently maintained. It makes precedence explicit without introducing a configuration inheritance engine or a dependency resolver. Reapplying an unchanged, nonconflicting policy to an unchanged filesystem should establish the same ordinary attribute state. Overlapping rules can still cause intermediate mutations on each run, and conflicts through filesystem aliases can prevent such a fixed point.

### Exceptions and bounded variability

A host policy cannot necessarily predict the complete contents of its filesystem. Projects and applications may establish their own legitimate permission distinctions. A recursive absolute assignment can destroy those distinctions, for example by clearing every executable bit in a source tree.

Leaving the entire subtree unmanaged avoids that information loss but also relinquishes control over properties that may still matter to the host. Automatically executing permission setters discovered in that subtree would instead delegate code execution to its contents, which is not an acceptable default for a privileged utility.

Exceptions provide a narrower form of delegation. A host can retain authority over ownership and public accessibility while preserving selected execute bits within a project region. Complete exceptions permit explicit delegation of all managed attributes. Neither mechanism discovers or executes local programs.

An exception deliberately trades exact-state enforcement for bounded variability. Preserving an execute bit means that the host does not determine whether it should be set. This is not equivalent to verifying the correctness of project-local permissions. The location and extent of permitted variability remain explicit host policy decisions.

Structural scope prevents an exception intended for one broad declaration from silently weakening unrelated declarations. Reset mode provides a separate, explicit means to disregard such delegations when absolute normalization is required.

### Policy independent of execution

Permission sheets represent the desired policy rather than an implementation of filesystem traversal. Their JSON structure provides standard serialization, arbitrary multiline formatting and compatibility with ordinary data-processing tools. Accepting consecutive complete sheets preserves direct stream composition without inventing a modified JSON grammar or requiring filenames as input.

A native executor avoids generating code, repeated shell expansion and subprocess coordination. It can reuse metadata obtained during traversal, combine ownership and mode handling and omit unnecessary mutation calls. Parsing the policy once per invocation keeps the executable independent of any compiled policy artifact. The main cost on large filesystems is likely to be metadata access and traversal, although the performance benefit requires measurement.

The interface remains a Unix utility: data enters through standard input, diagnostics leave through standard error, and the exit status reports success or failure. Execution can be incorporated into installation, restoration and maintenance procedures without a daemon, service framework or language runtime.

### Scope of assurance

Declarative permission enforcement is not a substitute for secure directory ownership, correct application behavior, filesystem isolation or platform security controls. A privileged program that consumes files from user-writable directories still trusts those directories, irrespective of individual file ownership. A policy cannot infer unknown legitimate exceptions, and it cannot guarantee correctness of state that changes concurrently or lies outside its authority.

The purpose of `permissions` is to make the intended ownership and ordinary permission state explicit and reproducible wherever that state is known, while allowing explicitly bounded variability wherever it is not. It complements the existing Unix permission mechanism by supplying a persistent representation of system intent.
