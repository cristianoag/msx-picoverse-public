# SSH UNAPI specification

## Index

[1. Introduction](#1-introduction)

[1.1. Design goals](#11-design-goals)

[1.2. Specification scope](#12-specification-scope)

[1.3. Modularity](#13-modularity)

[2. API identifier and version](#2-api-identifier-and-version)

[3. Error codes](#3-error-codes)

[4. API routines](#4-api-routines)

[4.1. Information gathering routines](#41-information-gathering-routines)

[4.1.1. UNAPI_GET_INFO: Obtain the implementation name and version](#411-unapi_get_info-obtain-the-implementation-name-and-version)

[4.1.2. SSH_GET_CAPAB: Get information about the SSH capabilities and features](#412-ssh_get_capab-get-information-about-the-ssh-capabilities-and-features)

[4.2. SSH common routines](#42-ssh-common-routines)

[4.2.1. SSH_OPEN: Open an SSH client connection](#421-ssh_open-open-an-ssh-client-connection)

[4.2.2. SSH_CLOSE: Close an SSH connection](#422-ssh_close-close-an-ssh-connection)

[4.2.3. SSH_STATE: Get the state of an SSH connection](#423-ssh_state-get-the-state-of-an-ssh-connection)

[4.2.4. SSH_SEND: Send data to an SSH connection](#424-ssh_send-send-data-to-an-ssh-connection)

[4.2.5. SSH_RCV: Receive data from an SSH connection](#425-ssh_rcv-receive-data-from-an-ssh-connection)

[4.2.6. SSH_AUTH_GET_CHALLENGE: Get the current keyboard-interactive authentication challenge](#426-ssh_auth_get_challenge-get-the-current-keyboard-interactive-authentication-challenge)

[4.2.7. SSH_AUTH_RESPOND: Respond to a keyboard-interactive authentication challenge](#427-ssh_auth_respond-respond-to-a-keyboard-interactive-authentication-challenge)

[4.2.8. SSH_ADD_KNOWN_HOST: Accept an unknown host key and resume connection](#428-ssh_add_known_host-accept-an-unknown-host-key-and-resume-connection)

[4.3. SSH Key Management routines](#43-ssh-key-management-routines)

[4.3.1. SSH_KEY_GEN: Generate a key pair](#431-ssh_key_gen-generate-a-key-pair)

[4.3.2. SSH_KEY_EXPORT: Export a key pair](#432-ssh_key_export-export-a-key-pair)

[4.3.3. SSH_KEY_IMPORT: Import a key pair](#433-ssh_key_import-import-a-key-pair)

[4.3.4. SSH_KEY_INFO: Get key pair information](#434-ssh_key_info-get-key-pair-information)

[4.4. SSH PTY specific routines](#44-ssh-pty-specific-routines)

[4.4.1. SSH_TERM_TYPE: Get/set the SSH terminal type](#441-ssh_term_type-getset-the-ssh-terminal-type)

[4.4.2. SSH_WIN_SIZE: Get/set the SSH window size](#442-ssh_win_size-getset-the-ssh-window-size)

[4.5. SSH SFTP specific routines](#45-ssh-sftp-specific-routines)

[4.6. SSH SCP specific routines](#46-ssh-scp-specific-routines)

[4.6.1. SSH_SCP_OPEN: Open a remote file for SCP transfer](#461-ssh_scp_open-open-a-remote-file-for-scp-transfer)

[4.6.2. SSH_SCP_READ: Read data from an open SCP file](#462-ssh_scp_read-read-data-from-an-open-scp-file)

[4.6.3. SSH_SCP_WRITE: Write data to an open SCP file](#463-ssh_scp_write-write-data-to-an-open-scp-file)

[4.6.4. SSH_SCP_CLOSE: Close the current SCP file](#464-ssh_scp_close-close-the-current-scp-file)

[4.7. Usage examples](#47-usage-examples)

[4.7.1. Keyboard-interactive authentication example](#471-keyboard-interactive-authentication-example)

[4.7.2. SCP receive, single file](#472-scp-receive-single-file)

[4.7.3. SCP receive, multiple files](#473-scp-receive-multiple-files)

[4.7.4. SCP send, single file](#474-scp-send-single-file)

[4.7.5. SCP send, multiple files](#475-scp-send-multiple-files)

## 1. Introduction

MSX-UNAPI is a standard procedure for defining, discovering and using new APIs
(Application Program Interfaces) for MSX computers. The MSX-UNAPI specification is
described [MSX%20UNAPI%20specification%201.1.md](./MSX%20UNAPI%20specification%201.1.md).

This document describes an UNAPI-compliant API for software that implements the SSH
protocol and its subsystems; that is, software that provides a secure network protocol.
The API focuses mainly on communicating with other computers through the PTY subsystem.
SCP is defined in section 4.6; SFTP is reserved for a future revision.

The main client applications for this API are networking tools such as an SSH PTY
terminal. This document is aimed at both developers of SSH UNAPI implementations and
developers of client applications that use them.

### 1.1. Design goals

There were two main goals when designing this specification:

- *Simplicity*. The goal is the simplest API that still allows useful SSH applications
on MSX computers.

- *Modularity*. Most capabilities in this API are optional, and implementations can
report which ones they support. Implementations can range from minimal to complete and
can be built up incrementally.

### 1.2. Specification scope

To keep the API simple, this specification covers the basic capabilities needed for SSH
networking applications:

- Opening an SSH connection.
- Communicating through implemented subsystems.
- RAW communication without a subsystem.

### 1.3. Modularity

Most capabilities defined in this specification are optional; implementations may cover
the full specification or only part of it. The fewer capabilities an implementation
provides, the more likely a client application is to fail, especially when a basic
capability is missing. An implementation without PTY support will not be very useful;
one that supports PTY but not keyboard-interactive authentication will probably still
work with most clients.

Modularity works in two ways:

1. The routine [SSH_GET_CAPAB](#412-ssh_get_capab-get-information-about-the-ssh-capabilities-and-features) returns a
"capabilities vector" with one bit for each capability defined in this specification.
A set bit means the capability is implemented.
2. All routines defined in this specification return an error code in register A. One
of these codes is `ERR_NOT_IMP`, returned when a routine for an unimplemented capability
is invoked (some routines return it only for certain input parameters).

Each routine description gives more details on which routines can be invoked, and how,
depending on the supported capabilities.

## 2. API identifier and version

The API identifier for the specification described in this document is "SSH" (without
the quotes). Per the UNAPI specification, API identifiers are case-insensitive.
The SSH API version described in this document is 1.0. The mandatory implementation
information routine must return this version in DE (see
[UNAPI_GET_INFO](#411-unapi_get_info-obtain-the-implementation-name-and-version)).

## 3. Error codes

All routines defined in this specification return an error code in register A. This
section lists all error codes with their numeric value, mnemonic, and a short
description. Each routine description lists the error codes that routine can return
and when. Return codes are shared with the TCP/IP UNAPI specification because SSH runs
on top of TCP/IP. Future SSH-specific error codes use the range 127 to 255.

| Code | Mnemonic               | Description                                                                     |
| ---- | ---------------------- | ------------------------------------------------------------------------------- |
| 0    | ERR_OK                 | Operation completed successfully                                                |
| 1    | ERR_NOT_IMP            | Capability not implemented                                                      |
| 2    | ERR_NO_NETWORK         | No network connection available                                                 |
| 3    | ERR_NO_DATA            | No incoming data available                                                      |
| 4    | ERR_INV_PARAM          | Invalid input parameter                                                         |
| 6    | ERR_INV_IP             | Invalid IP address                                                              |
| 9    | ERR_NO_FREE_CONN       | No free connections available                                                   |
| 10   | ERR_CONN_EXISTS        | Connection already exists                                                       |
| 11   | ERR_NO_CONN            | Connection does not exist                                                       |
| 12   | ERR_CONN_STATE         | Invalid connection state                                                        |
| 13   | ERR_BUFFER             | Insufficient output buffer space                                                |
| 15   | ERR_INV_OPER           | Invalid operation                                                               |
| 127  | SSH_ERR_NO_RSS         | Not enough memory to create a new session                                       |
| 128  | SSH_ERR_INV_KEY        | The key used as a password has an invalid format                               |
| 129  | SSH_ERR_PWD            | The key or password used to authenticate the session was not accepted          |
| 130  | SSH_ERR_PTY_REQ        | An error occurred while requesting a shell for PTY                              |
| 131  | SSH_ERR_AUTH_TRY_OTHER | The remote server denied the requested authentication mode                      |
| 132  | SSH_ERR_UNKNOWN_HOST   | The remote server's host key could not be verified against the known hosts list |
| 133  | SSH_ERR_NO_KEY         | No key pair has been loaded or generated                                     |
| 134  | SSH_ERR_KEY_INV_DATA   | The imported key data is invalid or in an unsupported format                 |
| 135  | SSH_ERR_BUSY           | The implementation cannot accept a new SSH_OPEN because another connection is pending host key approval. Close or resolve the pending connection first. |
| 136  | SSH_ERR_FILE_NOT_FOUND | The remote file does not exist                                                   |
| 137  | SSH_ERR_FILE_PERM      | Access to the remote file is denied                                              |
| 138  | SSH_ERR_FILE_IO        | Remote file transfer or SCP protocol error                                      |

## 4. API routines

This version of the SSH API defines routines for the PTY, RAW, and SCP subsystems.
The SFTP subsystem is reserved for a future revision. API implementations may define
their own additional implementation-specific routines, as described in the MSX-UNAPI
specification.

Routines are grouped into subsections by related behavior. Each subsection begins with
useful information about its routines. Some routines exchange data with the client
application through a memory buffer. The UNAPI specification allows implementations to
reject buffers in page 1 (4000h-7FFFh), so client software should not use that range
for destination buffers.

### 4.1. Information gathering routines

These routines provide information about the implementation's capabilities, working
parameters, and current state.

### 4.1.1. UNAPI_GET_INFO: Obtain the implementation name and version

- Input:
  - A = 0

- Output:
  - A = Error code
  - HL = Address of the implementation name string
  - DE = API specification version supported. D=primary, E=secondary.
  - BC = API implementation version. B=primary, C=secondary.

This routine is mandatory for all implementations of all UNAPI compliant APIs. It returns
basic information about the implementation itself: the implementation version, the
supported API version, and a pointer to the implementation description string.

The implementation name string must be placed in the same slot or segment of the
implementation code (or in page 3), must be zero terminated, must consist of printable
characters, and must be at most 63 characters long (not including the terminating zero).
Refer to the MSX-UNAPI specification for more details.

**ERROR CODES**

This routine never fails. ERR_OK is always returned.

### 4.1.2. SSH_GET_CAPAB: Get information about the SSH capabilities and features

- Input:
  - A = 1
  - B = Index of information block to retrieve:
    - 1: Capabilities information block 1

- Output:
    -  A = Error code

    When information block 1 is requested:

    - HL = Capabilities flags
    - B = Maximum simultaneous SSH connections supported
    - C = Free SSH connections currently available
    - DE = Maximum data size for command data in SSH functions (SSH_SEND, SSH_RCV, SSH_SCP_READ, SSH_SCP_WRITE, SSH_KEY_EXPORT, SSH_KEY_IMPORT, and any future data-transfer function). When a caller specifies a larger size in HL, the implementation uses the lower of the two values. (0 = no documented limit)

    No other information blocks are defined yet; the block index leaves room for adding
    them later.

As explained in ["Modularity"](#13-modularity), the SSH UNAPI specification is modular:
implementations may provide only a subset of its functionality. This routine reports the
capabilities actually available in a given implementation, along with working parameters
that may be useful to client applications.

Client applications should retrieve the capabilities flags at startup, before doing any
SSH operation. The flags form a bitfield with one bit for each capability defined by this
specification. A set bit means the capability is available and the client can invoke the
routines that provide it. A clear bit means the capability is not implemented, and
calling an associated routine returns ERR_NOT_IMP. Some routines depend on a capability
only for certain input parameters; each routine description gives the details.

The set of capabilities flags returned when information block 1 is requested is as follows.
Bit 0 is LSB of register L, bit 8 is LSB of register H.

- Bit 0: Supports PTY subsystem
- Bit 1: Supports SFTP subsystem
- Bit 2: Supports SCP subsystem
- Bit 3: Supports RAW connection
- Bit 4: Always set to 0
- Bit 5: Always set to 0
- Bit 6: Always set to 0
- Bit 7: Always set to 0
- Bit 8: Built-in TCP/IP
- Bit 9: Connection pool shared with built-in TCP/IP
- Bit 10: Supports Public Key Authentication (when set, SSH_KEY_GEN and SSH_KEY_INFO are mandatory)
- Bit 11: Supports Keyboard-Interactive Authentication
- Bit 12: Always set to 0
- Bit 13: Supports host key verification
- Bit 14: Supports Key Import/Export (SSH_KEY_IMPORT and SSH_KEY_EXPORT)
- Bit 15: Always set to 0

SSH can be implemented on a device that already provides TCP/IP UNAPI; in that case
capability bit 8 is set. When bit 8 is clear, the SSH implementation needs a separate
TCP/IP UNAPI device to communicate over the network. If bit 8 is set and bit 9 is also
set, opening an SSH connection reduces the number of free TCP/IP connections, and
opening a TCP/IP connection reduces the number of free SSH connections. Using the
built-in TCP/IP stack internally improves performance.

For most users, PTY is the main reason to want SSH on an MSX. Implementations should
support PTY.

It is also *strongly advised* to implement host key verification. After all, SSH is about
security, and for maximum security you *should* check the public key fingerprint of the
other end to avoid Man In The Middle attacks.

SSH is not feasible using only MSX host capabilities (i.e., a Z80 or R800 processor), so
it is expected that ALL SSH implementations use some form of hardware acceleration.
Ideally, all of it should be offloaded to hardware.

**ERROR CODES**

- ERR_OK

The requested information block has been returned.

- ERR_INV_PARAM

Invalid information block index specified.

### 4.2. SSH common routines

The routines in this section are used by all subsystems (OPEN, CLOSE, ADD_KNOWN_HOST,
AUTH_GET_CHALLENGE, AUTH_RESPOND) or by more than one subsystem (STATE, SEND, RCV).

#### 4.2.1. SSH_OPEN: Open an SSH client connection

- Input:
  - A = 2
  - HL = Address of the parameters block *(a block of at least 44 bytes is recommended)*

- Output:
  - A = Error code
  - B = Connection number

This routine opens a new SSH client connection to a remote server using the information
specified in the parameters block. The format of this block is:

- +0 (4): Remote IP address
- +4 (2): Remote port
- +6 (1): Subsystem:
  - 0: PTY
  - 1: SFTP
  - 2: SCP
  - 4: RAW
- +7 (1): Flags:
  - bit 0: Authentication method (0 = password, 1 = public key). Ignored when bit 2 is set.
  - bit 1: Anonymous Authentication. Cannot be combined with bit 0 (public key)
    or bit 2 (keyboard-interactive).
  - bit 2: Keyboard-Interactive Authentication. When set, the connection enters the
    AuthChallenge state after the SSH handshake, and the application must complete
    authentication using SSH_AUTH_GET_CHALLENGE and SSH_AUTH_RESPOND.
  - bit 3: Reserved for future use. Implementations ignore it.
  - bit 4: Host key verification. When set, the implementation checks the remote
    server's host key against the known hosts list after the SSH handshake. If the
    host key is unknown, SSH_ERR_UNKNOWN_HOST is returned along with a valid
    connection number, and the connection enters state 6 (HostUnknown). See the
    SSH_ERR_UNKNOWN_HOST error description below for more details.
  - bits 5-7: Reserved, must be zero

  The parameters block layout after the flags byte depends on the authentication method:

  For password (bits 0-2 = 000) method:
    +8 (variable):
      - 0 to X: username, zero terminated
      - X to end: password, zero terminated

  For public key (bits 0-2 = 001):
    +8 (variable):
      - 0 to X: username, zero terminated
      - X to end: no credentials follow (the implementation uses the stored key pair)

  For keyboard-interactive (bit 2 = 1):
    +8 (variable):
      - 0 to X: username, zero terminated
      - X to end: no password or key follows (only the username is provided)

  When flag bit 4 (host key verification) is set, make sure the parameters block has
  *AT LEAST* 44 bytes available, as the implementation may write the host key fingerprint
  into it.

This routine initiates the SSH connection process. The implementation must establish a
TCP connection to the specified remote IP address and port, perform the SSH handshake,
and authenticate using the provided credentials.
Once the SSH session is established, all operations needed for the requested subsystem
are performed. For PTY, a channel is opened, a pseudo-terminal (PTY) is requested with the
terminal type and window size previously set via SSH_TERM_TYPE and SSH_WIN_SIZE (or the
defaults), and then a remote shell is started. Data can then be exchanged using SSH_SEND
and SSH_RCV for PTY and RAW connections.
For SFTP and SCP subsystems, use the dedicated functions described in their respective
sections. For an SCP connection, SSH_OPEN performs the connection, handshake, and
authentication only; the first SSH_SCP_OPEN call starts the file transfer. SSH_SEND and
SSH_RCV cannot be used on an SCP connection.

When keyboard-interactive authentication is selected (flag bit 2 set), the authentication
process does not complete within SSH_OPEN. Instead, after the SSH handshake the connection
enters the AuthChallenge (state 5) state. The implementation does not open the SSH channel
or perform any subsystem-specific operations until authentication is completed via the
SSH_AUTH_GET_CHALLENGE and SSH_AUTH_RESPOND routines. The application must poll SSH_STATE
to detect when authentication succeeds (state transitions to Connected) or fails (state
transitions to Error).

When host key verification is selected (flag bit 4 set) the caller *MUST* ensure the
parameters block has at least 44 usable bytes. If SSH_ERR_UNKNOWN_HOST is returned, the
implementation writes the Base64-encoded SHA-256 hash of the remote server's public key
into the parameter block from its start, overwriting any parameters. It calculates the
hash, Base64-encodes it, removes the padding, and writes the result as a NUL-terminated
string.

When public key authentication is requested (flag bit 0 = 1), the implementation
authenticates using the key pair previously generated with SSH_KEY_GEN or imported
with SSH_KEY_IMPORT. If no key pair is available, SSH_ERR_NO_KEY is returned.

Only one SSH connection can exist per connection number. If the connection is opened
successfully, the returned connection number must be used in all subsequent SSH-related
routine calls.

**ERROR CODES**

- ERR_OK

The SSH connection has been initiated. The returned connection number is valid.

- ERR_NOT_IMP

The implementation does not support the requested subsystem, or public key or
keyboard-interactive authentication was requested but is not supported (see the
corresponding capability flag).

- ERR_INV_PARAM

  - An invalid parameter was specified.
  - A reserved flag was set (bits 5-7).
  - Zero was specified as the remote IP address.

- ERR_NO_NETWORK

No network connectivity is currently available.

- ERR_NO_FREE_CONN

There are no free connections available.

- ERR_NO_CONN

The TCP connection to the remote server could not be established, or the SSH handshake
or authentication failed.

- SSH_ERR_NO_RSS

There is not enough memory on the device handling SSH connections to create a new session.

- SSH_ERR_NO_KEY

No key pair has been loaded or generated (public key authentication requested but
no key pair available).

- SSH_ERR_INV_KEY

The key to be used as password is not in a valid format.

- SSH_ERR_PWD

The key or password used to authenticate the session was not accepted.

- SSH_ERR_PTY_REQ

An error occurred while requesting a shell for PTY.

- SSH_ERR_AUTH_TRY_OTHER

The remote server requires keyboard-interactive authentication but a different
authentication method was requested via the flags field.

- SSH_ERR_BUSY

  Another SSH connection is in the pending-host-key-approval state
  (SSH_ERR_UNKNOWN_HOST was returned and SSH_ADD_KNOWN_HOST has not been called
  yet). Only one connection can be in this state at a time. Close the pending
  connection first.

- SSH_ERR_UNKNOWN_HOST

  Host key verification was requested (flag bit 4 set) and the remote server's host
  key could not be verified against the known hosts list. The connection enters the
  HostUnknown (state 6) state.

  A valid connection number is returned in B. The SSH handshake is kept alive and
  the implementation caches the server's public key hash and the authentication
  credentials provided in the SSH_OPEN call.

The application must retrieve the SHA-256 hash fingerprint null terminated string
of the host public key from the parameters block (see above), and then choose one
of the following actions:

- **Accept the host**: Call SSH_ADD_KNOWN_HOST with the connection number.
  The implementation persists the cached hash to the known hosts list, then resumes
  the connection: authentication, channel opening, and subsystem setup are carried
  out using the credentials from the original SSH_OPEN call. The connection
  transitions to Connected (state 3) on success, or to Error (state 4) on failure.

- **Reject the host**: Call SSH_CLOSE with the connection number. The connection
  is terminated normally.

---

#### 4.2.2. SSH_CLOSE: Close an SSH connection

- Input:
  - A = 3
  - B = Connection number

- Output:
  - A = Error code

This routine closes the specified SSH connection. The SSH session is terminated, and
the connection number is freed. If an SCP file is open on the connection, it is aborted
and cleaned up. This routine is valid in any connection state, including AuthChallenge
(state 5) and HostUnknown (state 6).

**ERROR CODES**

- ERR_OK

The SSH connection has been closed.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

---

#### 4.2.3. SSH_STATE: Get the state of an SSH connection

- Input:
  - A = 4
  - B = Connection number

- Output:
  - A = Error code
  - B = Connection state
  - HL = State-dependent value (see description below)

This routine returns information about the current state of an open SSH connection.

The **connection state** value encodes the current state of the SSH session. It will be
one of the following values:

- 0: Closed. No SSH session exists for this connection number
- 1: Connecting. The underlying TCP connection is being established
- 2: Authenticating. TCP connected, SSH handshake and authentication in progress
- 3: Connected. SSH session established, channel open, data can be exchanged
- 4: Error. An error occurred during connection, authentication, or data exchange
- 5: AuthChallenge. SSH session handshake completed. The remote server has sent a
  keyboard-interactive authentication challenge. The application must retrieve it via
  SSH_AUTH_GET_CHALLENGE and respond via SSH_AUTH_RESPOND.
- 6: HostUnknown. SSH handshake completed but the remote server's host key was not
  found in the known hosts list. The application must either accept the host key via
  SSH_ADD_KNOWN_HOST (which resumes the connection) or close the connection via
  SSH_CLOSE.

The meaning of the **HL** register depends on the connection state:

- States 0-2, 4 (Closed, Connecting, Authenticating, Error): Ignore
- State 3 (Connected): For PTY and RAW connections, HL = Number of total available
  incoming bytes that can be retrieved by using the SSH_RCV routine. For SCP, HL = 0.
- State 5 (AuthChallenge): HL = Buffer size required to call SSH_AUTH_GET_CHALLENGE.
  The application should allocate a buffer of at least this size before calling
  SSH_AUTH_GET_CHALLENGE.
- State 6 (HostUnknown): Ignore

**ERROR CODES**

- ERR_OK

The requested information has been retrieved.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

---

#### 4.2.4. SSH_SEND: Send data to an SSH connection

- Input:
  - A = 5
  - B = Connection number
  - DE = Address of the data to send
  - HL = Data length

- Output:
  - A = Error code

This routine sends data to the SSH channel associated with the specified connection.
This works for PTY and RAW subsystems. For SFTP and SCP connections, use only the
functions designated for the subsystem; this routine returns ERR_CONN_STATE.

The implementation will use the lowest value between the maximum data size (returned
by SSH_GET_CAPAB in DE) and the data length provided by the caller in HL.

**ERROR CODES**

- ERR_OK

The data has been sent to the SSH channel.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The SSH connection is not in the "Connected" state (e.g., it is in AuthChallenge state)
or a failure occurred while sending.

- ERR_BUFFER

Insufficient buffer space to queue the data for sending.

---

#### 4.2.5. SSH_RCV: Receive data from an SSH connection

- Input:
  - A = 6
  - B = Connection number
  - DE = Address for the received data
  - HL = Maximum data size to retrieve

- Output:
  - A = Error code
  - BC = Number of bytes actually retrieved

This routine retrieves incoming data from the SSH channel associated with the specified
connection. This works for PTY and RAW subsystems. For SFTP and SCP connections, use only
the functions designated for the subsystem; this routine returns ERR_CONN_STATE.

The maximum number of bytes that can be retrieved is specified in HL. The actual number
of bytes retrieved is returned in BC. The implementation will use the lowest value between
the maximum data size (returned by SSH_GET_CAPAB in DE) and the buffer length provided
by the caller in HL. If no data is available, ERR_NO_DATA is returned.

**ERROR CODES**

- ERR_OK

Data has been retrieved and copied to the specified address.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The SSH connection is not in the "Connected" state (e.g., it is in AuthChallenge state)
or a failure occurred while reading.

- ERR_NO_DATA

No incoming data is available.

---

#### 4.2.6. SSH_AUTH_GET_CHALLENGE: Get the current keyboard-interactive authentication challenge

- Input:
  - A = 9
  - B = Connection number
  - DE = Address of the caller-provided buffer
  - HL = Maximum buffer size

- Output:
  - A = Error code
  - B = Number of prompts
  - C = Echo flags (bit N set = echo the response for prompt N)
  - BC = Number of bytes written to the buffer (or required size if ERR_BUFFER)

This routine retrieves the current keyboard-interactive authentication challenge from
the remote server for the specified connection. The connection must be in the
AuthChallenge (state 5) state; otherwise, ERR_CONN_STATE is returned.

The challenge data is written to the caller-provided buffer as a sequence of
zero-terminated strings in the following order:

  Name\0Instruction\0Prompt1\0Prompt2\0\0

- **Name**: A short name identifying the challenge (may be empty, i.e., starts with 00h).
- **Instruction**: A longer instruction or banner text (may be empty).
- **Prompt1, Prompt2, ...**: One zero-terminated string for each prompt, in order.
  The number of prompts is returned in register B.
- **Final terminator**: An additional zero byte after the last prompt string.

The **echo flags** in register C indicate, for each prompt, whether the user's response
should be displayed (echoed) as it is typed. If bit N is set, the response to prompt N
should be echoed; if cleared, the response should not be echoed (e.g., for passwords).

If the supplied buffer is too small to hold the complete challenge data, ERR_BUFFER is
returned, no data is consumed from the implementation's internal state, and BC returns
the required buffer size. The caller may retry with a larger buffer. The application can
determine the required size in advance by calling SSH_STATE while the connection is in
AuthChallenge state, which returns the required buffer size in HL.

**ERROR CODES**

- ERR_OK

The challenge data has been written to the buffer.

- ERR_NOT_IMP

Keyboard-interactive authentication is not supported.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The connection is not in the AuthChallenge state.

- ERR_BUFFER

The supplied buffer is too small. BC returns the required size. No data is consumed;
the caller may retry with a larger buffer.

---

#### 4.2.7. SSH_AUTH_RESPOND: Respond to a keyboard-interactive authentication challenge

- Input:
  - A = 10
  - B = Connection number
  - DE = Address of the response block
  - HL = Length of the response block

- Output:
  - A = Error code

This routine sends responses to the current keyboard-interactive authentication
challenge for the specified connection. The connection must be in the AuthChallenge
(state 5) state; otherwise, ERR_CONN_STATE is returned.

The response block format is:

  +0 (1): Number of responses (must match the number of prompts from the challenge)
  +1 (variable): Response string for prompt 1, zero terminated
  ... (variable): Response string for prompt 2, zero terminated
  ... ...
  ... (1): Additional zero terminator (final 00h)

The number of responses must match the number of prompts returned by the last
SSH_AUTH_GET_CHALLENGE call. Each response is provided as a zero-terminated string in
the same order as the prompts.

After sending the responses, the connection state transitions as follows:

- **Connected** (state 3): Authentication succeeded. The implementation completes the
  SSH channel opening and performs the subsystem operations appropriate for the
  subsystem requested in SSH_OPEN (e.g., for PTY, request a pseudo-terminal and start
  the remote shell).
- **AuthChallenge** (state 5): The server has sent another challenge. The application
  should call SSH_AUTH_GET_CHALLENGE again and repeat the process (multi-round
  authentication).
- **Error** (state 4): Authentication failed.

**ERROR CODES**

- ERR_OK

The response has been sent to the server.

- ERR_NOT_IMP

Keyboard-interactive authentication is not supported.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The connection is not in the AuthChallenge state.

- SSH_ERR_PWD

The remote server did not accept the provided responses.

---

#### 4.2.8. SSH_ADD_KNOWN_HOST: Accept an unknown host key and resume connection

- Input:
  - A = 11
  - B = Connection number (returned by SSH_OPEN when SSH_ERR_UNKNOWN_HOST was produced)

- Output:
  - A = Error code

This routine accepts the remote server's host key that was found unknown during
a prior SSH_OPEN call with flag bit 4 set. The implementation persists the
cached host key hash to its known hosts list, then **resumes** the connection
from where it was suspended:

1. The host key hash is added to the persistent known hosts list.
2. Authentication proceeds using the credentials originally provided in SSH_OPEN.
3. If authentication succeeds, the SSH channel is opened.
4. If a subsystem was requested (PTY, RAW, etc.), the subsystem setup is performed.

After a successful call, the connection transitions to **Connected** (state 3)
and is ready for use as described for the selected subsystem, exactly as if
SSH_OPEN had returned ERR_OK directly.

If any step fails, an appropriate error code is returned and the connection
transitions to **Error** (state 4).

**ERROR CODES**

- ERR_OK

The host key has been accepted, stored in the known hosts list, and the
connection has been fully established. The connection is in Connected state.

- ERR_NOT_IMP

Host key verification is not supported (capability bit 13 not set).

- ERR_NO_CONN

There is no SSH connection open with the specified number, or the connection
is not in the HostUnknown (state 6) state.

- ERR_BUFFER

Implementations with a fixed known-hosts list limit may return this error when
the list is full. Implementations with an unbounded list do not return it.

- ERR_NO_DATA

The host key hash could not be persisted to storage (e.g., filesystem error).

- SSH_ERR_PWD

The key or password used to authenticate the session was not accepted.

- SSH_ERR_PTY_REQ

An error occurred while requesting a shell for PTY.

---

### 4.3. SSH Key Management routines

These routines manage the key pair used for public key authentication. The key pair is
generated, imported, or queried independently of any SSH connection, and is stored
persistently by the implementation. When public key authentication is requested via
SSH_OPEN, the implementation uses the key pair managed by these routines.

If bit 10 (Public Key Authentication) is set in the SSH_GET_CAPAB capabilities flags,
SSH_KEY_GEN and SSH_KEY_INFO are mandatory. SSH_KEY_IMPORT and SSH_KEY_EXPORT are
optional, indicated by bit 14 (Key Import/Export).

#### 4.3.1. SSH_KEY_GEN: Generate a key pair

- Input:
  - A = 12

- Output:
  - A = Error code

This routine generates a new key pair and stores it persistently by the implementation.

It is up to each implementation to determine the key type (e.g., RSA, Ed25519) and
key size that best fits its capabilities. The newly generated key pair replaces any
previously stored key pair.

**ERROR CODES**

- ERR_OK

The key pair has been generated and stored.

- ERR_NOT_IMP

Key generation is not implemented (capability bit 10 not set).

- SSH_ERR_NO_RSS

There is not enough memory on the device to generate a key pair.

---

#### 4.3.2. SSH_KEY_EXPORT: Export a key pair

- Input:
  - A = 13
  - B = What to export:
    - 0: Private key only
    - 1: Public key only
    - 2: Both (private + public, separated by a zero byte)
  - DE = Address of the output buffer
  - HL = Maximum data size for this chunk

- Output:
  - A = Error code
  - BC = Number of bytes written to the buffer
  - H = Status flags:
    - bit 0: 1 = last block (export complete, no more data available)

This routine exports the currently stored key pair (or a selected portion) to a
caller-provided buffer. Because keys can be larger than the maximum data per call
(returned by SSH_GET_CAPAB in DE), the export uses an internal cursor and supports
chunked transfer.

The private key is exported exactly as stored internally by the implementation (PEM
format). The public key is exported in OpenSSH Base64 format, extracted from the
stored private key.

On the first call, the implementation initializes the internal export cursor for the
requested B value. Subsequent calls continue from where the previous call left off.
To export a different portion (e.g., switch from private to public), the caller must
complete the current export first.

The implementation will use the lowest value between the maximum data size (returned
by SSH_GET_CAPAB in DE) and the buffer length provided by the caller in HL.

**ERROR CODES**

- ERR_OK

The data has been written to the buffer.

- ERR_NOT_IMP

Key export is not implemented (capability bit 14 not set).

- SSH_ERR_NO_KEY

No key pair has been loaded or generated.

- ERR_BUFFER

Insufficient output buffer space.

- ERR_INV_PARAM

An invalid value was specified for B.

---

#### 4.3.3. SSH_KEY_IMPORT: Import a key pair

- Input:
  - A = 14
  - C = Control flags:
    - bit 0: 1 = this is the last block (final chunk)
    - bits 1-7: Reserved, must be zero
  - DE = Address of the input buffer with key data
  - HL = Data length of this chunk

- Output:
  - A = Error code

This routine imports a private key file into the implementation in one or more chunks.
The implementation validates the private key, extracts the public key from it, and
stores both persistently, replacing any previously stored key pair.

When C bit 0 is 0, the implementation accumulates the data and waits for the next chunk.
When C bit 0 is 1, the implementation finalizes the import, validates the complete
private key, and stores the key pair.

The input data is the raw content of a private key file in a format supported by the
implementation (for example, PEM format with "BEGIN EC PRIVATE KEY",
"BEGIN RSA PRIVATE KEY", or "BEGIN OPENSSH PRIVATE KEY" headers). It is up to each
implementation to document what key types, formats, and sizes it accepts.

The implementation will use the lowest value between the maximum data size (returned
by SSH_GET_CAPAB in DE) and the data length provided by the caller in HL.

**ERROR CODES**

- ERR_OK

The key pair has been imported and stored.

- ERR_NOT_IMP

Key import is not implemented (capability bit 14 not set).

- SSH_ERR_KEY_INV_DATA

The provided private key data is invalid, corrupt, or in an unsupported format.

- ERR_INV_PARAM

An invalid parameter was specified.

- ERR_BUFFER

Insufficient buffer space to accumulate the key data.

---

#### 4.3.4. SSH_KEY_INFO: Get key pair information

- Input:
  - A = 15
  - DE = Address of the fingerprint buffer (must have at least 44 bytes).
    Set to 0 if only checking key presence.

- Output:
  - A = Error code
  - B = Key status flags:
    - bit 0: 1 = a key pair is currently stored

This routine returns information about the currently stored key pair.

If DE = 0, the routine only checks whether a key pair is stored: ERR_OK is returned and
bit 0 of B indicates the result.

If DE is not zero and a key pair is stored, the routine writes the unpadded Base64
SHA-256 public key fingerprint as a null-terminated string to the buffer. The buffer
must have at least 44 bytes.

If DE is not zero and no key pair is stored, SSH_ERR_NO_KEY is returned.

**ERROR CODES**

- ERR_OK

The requested information has been returned.

- ERR_NOT_IMP

Key information is not implemented (capability bit 10 not set).

- SSH_ERR_NO_KEY

No key pair has been loaded or generated.

---

### 4.4. SSH PTY specific routines

#### 4.4.1. SSH_TERM_TYPE: Get/set the SSH terminal type

- Input:
  - A = 7
  - C = Operation:
    - 0: Get the current terminal type
    - 1: Set the terminal type
  - D = Terminal type (only when C=1)

- Output (when C=0):
  - A = Error code
  - D = Terminal type

- Output (when C=1):
  - A = Error code

This routine gets or sets the terminal type string that is sent to the remote SSH server
when requesting a pseudo-terminal (PTY). The terminal type tells the remote server how
to format the output and which control sequences the client terminal understands. The
application calling this function is responsible for actually emulating this terminal type;
the implementation only stores the value and sends it to the remote server.

The following terminal types are defined:

| Value | Description                        |
| ----- | ---------------------------------- |
| 0     | VT-52                              |
| 1     | ANSI (16 colors)                   |
| 2     | xterm                              |
| 3–255 | Reserved for future terminal types |

When a new SSH connection is opened, the terminal type is set to VT-52 (0) by default,
unless it has been explicitly changed before opening the connection. This setting DOES NOT
apply to currently open PTY sessions, only for connections created after setting it. Get
DOES NOT read the currently open PTY session value, but the value set to be used for the
next connection created.

**ERROR CODES**

- ERR_OK

The operation completed successfully.

- ERR_NOT_IMP

There is no PTY subsystem capability.

- ERR_INV_PARAM

  - An invalid value was specified for the operation (C).
  - An invalid terminal type was specified.

---

#### 4.4.2. SSH_WIN_SIZE: Get/set the SSH window size

- Input:
  - A = 8
  - C = Operation:
    - 0: Get the current window size
    - 1: Set the window size
  - H = Number of rows (only when C=1)
  - L = Number of columns (only when C=1)

- Output (when C=0):
  - A = Error code
  - H = Number of rows
  - L = Number of columns

- Output (when C=1):
  - A = Error code

This routine gets or sets the terminal window size (number of rows and columns) that is
sent to the remote SSH server. The server may use this information to format its output
(for example, pagination or line wrapping).

When a new SSH connection is opened, the window size is set to 24 rows and 40 columns
by default, unless it has been explicitly changed before opening the connection. This
setting DOES NOT apply to currently open PTY sessions, only for connections created
after setting it. Get DOES NOT read the currently open PTY session value, but the value
set to be used for the next connection created.

**ERROR CODES**

- ERR_OK

The operation completed successfully.

- ERR_NOT_IMP

There is no PTY subsystem capability.

- ERR_INV_PARAM

  - An invalid value was specified for the operation (C).
  - Zero was specified for rows or columns.

---

### 4.5. SSH SFTP specific routines

To be defined in a future revision

### 4.6. SSH SCP specific routines

These routines move one remote file at a time over an SSH connection opened with
subsystem 2 (SCP). SSH_OPEN establishes and authenticates the SSH session; SSH_CLOSE
ends it. SSH_SCP_OPEN and SSH_SCP_CLOSE open and close one remote file. After
SSH_SCP_CLOSE, the SSH connection stays open and may sit idle until the next file is
opened or the connection is closed.

SCP has no directory listing, attribute query, seek, or resume support. The path passed
to SSH_SCP_OPEN names one remote file. A client that needs several files repeats the
open, transfer, and close sequence over the same SSH connection. Wildcard expansion and
recursive directory transfer are outside this version of the API.

Capability bit 2 in SSH_GET_CAPAB must be set only when all routines in this section are
available. If the bit is clear, these routines return ERR_NOT_IMP.

#### 4.6.1. SSH_SCP_OPEN: Open a remote file for SCP transfer

- Input:
  - A = 16
  - B = Connection number
  - C = Transfer flags:
    - bit 0: 0 = send file from the MSX to the remote host, 1 = receive file from the remote host
    - bits 1-7: Reserved, must be zero
  - HL = Address of the SCP parameter block

The parameter block is laid out as follows:

- +0 (8): File size, 64-bit unsigned value, least significant byte first
  - Send: input. Exact number of bytes the client will send.
  - Receive: output. Filled by the implementation with the size reported by the remote host.
- +8 (2): Unix permission mode, 16-bit value, least significant byte first
  - Send: input. Permission mode requested for the remote file. If zero, the implementation uses its default mode.
  - Receive: output. Filled by the implementation with the mode reported by the remote host.
- +10 (variable): Remote path, zero-terminated string
  - Send: input. Complete remote destination path.
  - Receive: input. Complete remote source path.

The remote path is passed to the SCP side on the remote host. It must use the syntax
accepted by that host and its SCP implementation; MSX-DOS file names and paths are not
translated. The routine does not modify the path string.

On success, one SCP file is open on the connection in the selected direction. A
connection can have only one SCP file open at a time. For a send operation, the client
must write exactly the number of bytes declared in the file size field. For a receive
operation, the size and mode fields are filled before the routine returns.

**ERROR CODES**

- ERR_OK

The file has been opened.

- ERR_NOT_IMP

The SCP subsystem capability is not available.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The connection is not in the Connected state (state 3), or an SCP file is already open
on this connection.

- ERR_INV_PARAM

Reserved flag bits are set, or the remote path is empty.

- SSH_ERR_NO_RSS

There is not enough memory to open the file transfer.

- SSH_ERR_FILE_NOT_FOUND

The remote file does not exist (receive operation).

- SSH_ERR_FILE_PERM

Access to the remote file was denied.

- SSH_ERR_FILE_IO

The remote SCP operation failed.

#### 4.6.2. SSH_SCP_READ: Read data from an open SCP file

- Input:
  - A = 17
  - B = Connection number
  - DE = Address of the destination buffer
  - HL = Maximum number of bytes to read

- Output:
  - A = Error code
  - BC = Number of bytes read

This routine reads sequentially from the current file opened for receive. It is valid
only while a receive SCP file is open on the connection.

The implementation uses the lower of the value in HL and the maximum data size returned
by SSH_GET_CAPAB in DE. A call may return fewer bytes than requested. Once all bytes of
the file have been read, the routine returns ERR_OK with BC = 0. As noted in section 4,
the destination buffer must not be in page 1.

**ERROR CODES**

- ERR_OK

Data has been read and copied to the destination buffer. BC = 0 means the end of the file
has been reached.

- ERR_NOT_IMP

The SCP subsystem capability is not available.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The connection is not in the Connected state (state 3), no SCP file is open, or the open
file is a send file.

- ERR_NO_DATA

No data was available before the implementation timeout and the end of the file has not
been reached. The client may retry the call.

- SSH_ERR_FILE_IO

The remote file transfer or SCP protocol failed.

#### 4.6.3. SSH_SCP_WRITE: Write data to an open SCP file

- Input:
  - A = 18
  - B = Connection number
  - DE = Address of the source data
  - HL = Number of bytes to write

- Output:
  - A = Error code
  - BC = Number of bytes written

This routine writes sequentially to the current file opened for send. It is valid only
while a send SCP file is open on the connection.

The implementation uses the lower of the value in HL and the maximum data size returned
by SSH_GET_CAPAB in DE. A call may accept fewer bytes than provided; BC reports how many
bytes were accepted. The client advances the source buffer by BC and retries the rest.
The total number of bytes written must not exceed the file size declared in SSH_SCP_OPEN;
a write that would exceed that size returns ERR_INV_OPER and writes no data. If HL is
zero, the routine returns ERR_OK with BC = 0.

**ERROR CODES**

- ERR_OK

One or more bytes have been written, or HL was zero.

- ERR_NOT_IMP

The SCP subsystem capability is not available.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

The connection is not in the Connected state (state 3), no SCP file is open, or the open
file is a receive file.

- ERR_NO_DATA

No bytes were accepted before the implementation timeout. BC = 0 and the client may
retry.

- ERR_BUFFER

The implementation cannot queue data at this time. BC = 0 and the client may retry.

- ERR_INV_OPER

The write would exceed the declared file size.

- SSH_ERR_FILE_IO

The remote file transfer or SCP protocol failed.

#### 4.6.4. SSH_SCP_CLOSE: Close the current SCP file

- Input:
  - A = 19
  - B = Connection number

- Output:
  - A = Error code

This routine finishes the current SCP file transfer and releases its state. It is valid
only while an SCP file is open on the connection.

For a send operation, the client must have written exactly the declared number of bytes.
If fewer bytes were sent, the transfer is aborted and SSH_ERR_FILE_IO is returned. For a
receive operation, the transfer is complete once all declared bytes have been read;
closing the file before that aborts the transfer and returns SSH_ERR_FILE_IO.

After this routine returns, whether it succeeded or failed, no SCP file is open on the
connection. If the SSH connection is still in the Connected state (state 3), it stays
open for another SSH_SCP_OPEN call or SSH_CLOSE. The implementation manages any
underlying SCP channel; SSH_SCP_CLOSE does not close the SSH connection itself.

**ERROR CODES**

- ERR_OK

The file transfer completed and the file has been closed.

- ERR_NOT_IMP

The SCP subsystem capability is not available.

- ERR_NO_CONN

There is no SSH connection open with the specified number.

- ERR_CONN_STATE

No SCP file is open on the connection.

- SSH_ERR_FILE_IO

The transfer was incomplete, or the remote SCP operation failed.

### 4.7. Usage examples

#### 4.7.1. Keyboard-interactive authentication example

The sequence diagram below shows a keyboard-interactive authentication session:

```mermaid
sequenceDiagram
    participant App as Application
    participant Impl as SSH Implementation
    participant Server as Remote Server

    App->>Impl: SSH_OPEN(bit2=1, user)
    Impl-->>App: ERR_OK, conn=B
    Impl->>Server: TCP connect
    Server-->>Impl: TCP established
    Impl->>Server: SSH handshake
    Server-->>Impl: handshake done
    Impl->>Server: "none" auth probe
    Server-->>Impl: keyboard-interactive challenge
    App->>Impl: SSH_STATE(conn)
    Impl-->>App: B=5 (AuthChallenge), HL=n
    App->>Impl: SSH_AUTH_GET_CHALLENGE(conn)
    Impl-->>App: prompts, echo_flags, data
    Note over App: Display: Name, Instruction<br/>For each prompt: print prompt string, read user input<br/>Build response block
    App->>Impl: SSH_AUTH_RESPOND(conn, resp)
    Impl->>Server: responses
    Server-->>Impl: auth result
    App->>Impl: SSH_STATE(conn)
    Impl-->>App: state
    Note over App: If state == AuthChallenge: goto GET_CHALLENGE<br/>If state == Connected: use SSH_SEND/SSH_RCV<br/>If state == Error: abort
```

The C code below shows the same flow. Routines are written as function calls for
clarity; real UNAPI calls use registers.

```c
/*
 * Example: keyboard-interactive SSH login.
 * Assumes SSH_OPEN was called with bit 2 set and returned conn.
 * Assumes terminal type and window size were configured beforehand.
 */

struct ssh_open_params {
    uint32_t ip;          // +0: remote IP address
    uint16_t port;        // +4: remote port
    uint8_t  subsystem;   // +6: subsystem (0 = PTY)
    uint8_t  flags;       // +7: flags (bit 2 = keyboard-interactive)
    char     username[];  // +8: zero-terminated username
};

uint8_t ssh_login_keyboard_interactive(uint8_t conn)
{
    uint8_t  challenge_buf[512];
    uint8_t  response_buf[256];
    uint8_t  state, num_prompts, echo_flags;
    uint16_t size;

    while (1) {
        // Check connection state
        state = ssh_state(conn);  // A = 4

        if (state == STATE_CONNECTED) {
            // PTY + shell ready, proceed with data exchange
            return ERR_OK;
        }

        if (state == STATE_ERROR) {
            return SSH_ERR_PWD;
        }

        if (state != STATE_AUTH_CHALLENGE) {
            // Still connecting or authenticating, wait
            continue;
        }

        // Retrieve the challenge
        num_prompts = ssh_auth_get_challenge(
            conn,
            challenge_buf,
            sizeof(challenge_buf),
            &echo_flags,
            &size
        );

        if (num_prompts == 0) {
            return ERR_CONN_STATE;
        }

        // Parse: Name\0 Instruction\0 Prompt1\0 Prompt2\0 \0
        char *name        = (char *)challenge_buf;
        char *instruction = name + strlen(name) + 1;
        char *prompt_ptr  = instruction + strlen(instruction) + 1;

        // Display challenge info
        if (name[0] != '\0')
            printf("%s\n", name);
        if (instruction[0] != '\0')
            printf("%s\n", instruction);

        // Build response block
        response_buf[0] = num_prompts;   // count byte
        uint8_t *resp_ptr = response_buf + 1;

        for (uint8_t i = 0; i < num_prompts; i++) {
            uint8_t echo = (echo_flags >> i) & 1;

            printf("%s: ", prompt_ptr);

            if (echo) {
                // Echo input (e.g., username)
                gets((char *)resp_ptr);
            } else {
                // No echo (e.g., password)
                get_password_no_echo((char *)resp_ptr);
                printf("\n");
            }

            resp_ptr += strlen((char *)resp_ptr) + 1;
            prompt_ptr += strlen(prompt_ptr) + 1; // next prompt string
        }

        *resp_ptr++ = '\0';  // final terminator

        // Send responses
        uint8_t err = ssh_auth_respond(conn, response_buf);
        if (err != ERR_OK)
            return err;

        // Loop: check state again (Connected, AuthChallenge, or Error)
    }
}
```

#### 4.7.2. SCP receive, single file

This chart uses the regular SSH routines for the session and the SCP file routines to
receive one remote file. The remote path is a zero-terminated string; for example
`/home/ducasp/file.txt` on a Unix-like host or `C:/temp/file.txt` on a Windows host.

```mermaid
flowchart TD
    A([Start]) --> B["SSH_OPEN<br/>subsystem = 2 (SCP)<br/>connect and authenticate"]
    B --> BQ{"ERR_OK?"}
    BQ -->|no| BX([Handle SSH error])
    BQ -->|yes| C["SSH_SCP_OPEN<br/>C bit 0 = 1 (receive)<br/>parameter block path = remote file"]
    C --> CQ{"ERR_OK?"}
    CQ -->|no| Z["SSH_CLOSE"]
    CQ -->|yes| D["Open local MSX file for writing"]
    D --> E["SSH_SCP_READ<br/>DE = buffer, HL = max chunk"]
    E --> EQ{"ERR_NO_DATA?"}
    EQ -->|yes| E
    EQ -->|no| EQ2{"ERR_OK and BC > 0?"}
    EQ2 -->|yes| F["Write BC bytes to local MSX file"]
    F --> E
    EQ2 -->|no| EQ3{"ERR_OK and BC = 0 (EOF)?"}
    EQ3 -->|yes| G["Close local MSX file"]
    EQ3 -->|no| ERR["Close local MSX file<br/>SSH_SCP_CLOSE (cleanup)<br/>SSH_CLOSE"]
    G --> H["SSH_SCP_CLOSE<br/>finish current file"]
    H --> Z
    Z --> End([End])
```

#### 4.7.3. SCP receive, multiple files

Each file gets its own `SSH_SCP_OPEN` and `SSH_SCP_CLOSE` pair. The SSH session stays
open between files and may sit idle while the next remote path is selected.

```mermaid
flowchart TD
    A([Start]) --> B["SSH_OPEN<br/>subsystem = 2 (SCP)<br/>connect and authenticate"]
    B --> BQ{"ERR_OK?"}
    BQ -->|no| BX([Handle SSH error])
    BQ -->|yes| N["Select next remote file path<br/>(from the client's file list)"]
    N --> M{"More files?"}
    M -->|no| Z["SSH_CLOSE"]
    M -->|yes| C["SSH_SCP_OPEN<br/>C bit 0 = 1 (receive)<br/>path = current remote file"]
    C --> CQ{"ERR_OK?"}
    CQ -->|no| N
    CQ -->|yes| D["Open local MSX file for writing"]
    D --> E["SSH_SCP_READ<br/>DE = buffer, HL = max chunk"]
    E --> EQ{"ERR_NO_DATA?"}
    EQ -->|yes| E
    EQ -->|no| EQ2{"ERR_OK and BC > 0?"}
    EQ2 -->|yes| F["Write BC bytes to local MSX file"]
    F --> E
    EQ2 -->|no| EQ3{"ERR_OK and BC = 0 (EOF)?"}
    EQ3 -->|yes| G["Close local MSX file<br/>SSH_SCP_CLOSE (finish current file)"]
    G --> N
    EQ3 -->|no| X["Close local MSX file<br/>SSH_SCP_CLOSE (abort current file)"]
    X --> N
    Z --> End([End])
```

#### 4.7.4. SCP send, single file

To send a file, get its size from the local MSX file before `SSH_SCP_OPEN` so the
parameter block declares the exact number of bytes that will be written. The remote path
names the complete destination file.

```mermaid
flowchart TD
    A([Start]) --> B["SSH_OPEN<br/>subsystem = 2 (SCP)<br/>connect and authenticate"]
    B --> BQ{"ERR_OK?"}
    BQ -->|no| BX([Handle SSH error])
    BQ -->|yes| F["Open local MSX file for reading<br/>read its file size"]
    F --> FQ{"Open OK?"}
    FQ -->|no| Z["SSH_CLOSE"]
    FQ -->|yes| G["Fill parameter block:<br/>file size, mode, remote destination path"]
    G --> C["SSH_SCP_OPEN<br/>C bit 0 = 0 (send)"]
    C --> CQ{"ERR_OK?"}
    CQ -->|no| X["Close local MSX file"]
    X --> Z
    CQ -->|yes| H["Read next chunk from local MSX file"]
    H --> HQ{"End of local file?"}
    HQ -->|yes| I["Close local MSX file"]
    I --> J["SSH_SCP_CLOSE<br/>verify declared bytes were sent"]
    J --> Z
    HQ -->|no| K["SSH_SCP_WRITE<br/>DE = buffer, HL = chunk length"]
    K --> KQ{"ERR_NO_DATA or ERR_BUFFER?"}
    KQ -->|yes| K
    KQ -->|no| KQ2{"ERR_OK and BC > 0?"}
    KQ2 -->|no| ERR["Close local MSX file<br/>SSH_SCP_CLOSE (abort)<br/>SSH_CLOSE"]
    KQ2 -->|yes| L["Advance buffer by BC<br/>keep remaining bytes for next write"]
    L --> KQ3{"All bytes of chunk written?"}
    KQ3 -->|no| K
    KQ3 -->|yes| H
    Z --> End([End])
```

#### 4.7.5. SCP send, multiple files

The SSH session stays open between files. Repeat the open, write, and close steps for
each local file, then close the SSH session.

```mermaid
flowchart TD
    A([Start]) --> B["SSH_OPEN<br/>subsystem = 2 (SCP)<br/>connect and authenticate"]
    B --> BQ{"ERR_OK?"}
    BQ -->|no| BX([Handle SSH error])
    BQ -->|yes| N["Select next local MSX file to send"]
    N --> M{"More local files?"}
    M -->|no| Z["SSH_CLOSE"]
    M -->|yes| F["Open local MSX file<br/>read its file size"]
    F --> FQ{"Open OK?"}
    FQ -->|no| N
    FQ -->|yes| G["Fill parameter block:<br/>file size, mode, remote destination path"]
    G --> C["SSH_SCP_OPEN<br/>C bit 0 = 0 (send)"]
    C --> CQ{"ERR_OK?"}
    CQ -->|no| X["Close local MSX file"]
    X --> N
    CQ -->|yes| H["SSH_SCP_WRITE chunk loop<br/>until all declared bytes are sent"]
    H --> HQ{"Transfer OK?"}
    HQ -->|no| X2["Close local MSX file<br/>SSH_SCP_CLOSE (abort current file)"]
    X2 --> N
    HQ -->|yes| I["Close local MSX file<br/>SSH_SCP_CLOSE (finish current file)"]
    I --> N
    Z --> End([End])
```

---

## 5. Change log

This section lists the changes introduced in each version of the specification.

### Version 1.0

- First version
- Added SCP file transfer routines and usage flowcharts.
