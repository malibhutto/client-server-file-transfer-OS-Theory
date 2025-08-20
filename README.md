# OS File Transfer Client/Server (C, POSIX)

Simple TCP client/server for authenticated messaging and file transfer.

## Features

- Username/password authentication (plaintext for demo)
- Commands: message, `upload <file>`, `download <file>`, `screenshot`, `exit`
- Concurrency: each client handled in a thread; file ops limited via semaphore
- Robust, size-prefixed file transfer with explicit handshake
- Filenames sanitized and confined to `uploads/` directory on server

## Requirements

- Linux (POSIX). Uses sockets, pthreads, semaphores; screenshot uses `gnome-screenshot`.
- GCC or Clang.

## Build

```bash
make
```

Outputs `server` and `client` binaries.

## Run

1. Start server:

```bash
./server
```

2. In another terminal, start client:

```bash
./client
```

## Usage

- On connect, enter username and password. Demo users are in `users.txt` (format: `username password`).
- After auth:
  - `upload <path>`: sends local file to server → stored under `uploads/<basename>`
  - `download <name>`: receives from server `uploads/<name>` → saved to CWD
  - `screenshot`: server captures and sends `screenshot.png` (Linux + GNOME required)
  - other text: sent as a message; server replies `Message received`
  - `exit`: close connection

## Protocol (text lines end with `\n`)

- Client auth:
  - S: `Enter username:`
  - C: `<username>`
  - S: `Enter password:`
  - C: `<password>`
  - S: `Authentication successful. Welcome!` or `Authentication failed. Goodbye.`
- Upload:
  - C: `upload <name>`
  - S: `READY`
  - C: `SIZE <bytes>`\n + raw `<bytes>`
  - S: `DONE`
- Download/Screenshot:
  - C: `download <name>` or `screenshot`
  - S: `SIZE <bytes>`
  - C: `READY`
  - S: raw `<bytes>` + `DONE`

## Security Notes

- Credentials are plaintext and sent over TCP without TLS. For demo only.
- Do not commit real credentials. Prefer password hashes in production.
- Server restricts files to `uploads/` and sanitizes filenames.

## Windows

Not supported in this demo. Porting requires Winsock, Windows threads, and screenshot alternative.

## License

MIT
