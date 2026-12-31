#!/usr/bin/env node
// http2-no-connect-protocol-server.js
// Copyright 2026 Qore Technologies, s.r.o.
// A TLS server that speaks HTTP/2 but does not advertise SETTINGS_ENABLE_CONNECT_PROTOCOL (RFC 8441), as nginx with
// "http2 on", and answers every HTTP/1.1 request (such as a WebSocket Upgrade) with 200 and a page.  Prints
// "READY <port>" when it listens (on a port that the system chooses).  For each "COUNT" line on its standard input, it
// prints "CONNECTIONS <n>": the number of TLS connections that completed their handshake so far; as the server
// handles its input after the events that precede it, a count asked for after a client finished is final.
// Usage: http2-no-connect-protocol-server.js <cert.pem> <key.pem> [client.pem|- [port]]

'use strict';

const fs = require('fs');
const http2 = require('http2');

if (process.argv.length < 4) {
  console.error('Usage: http2-no-connect-protocol-server.js <cert.pem> <key.pem> [client.pem|- [port]]');
  process.exit(2);
}

// With an expected client certificate, still serve other connections but leave them out of COUNT.
const expected = process.argv[4] && process.argv[4] !== '-'
  && new (require('crypto').X509Certificate)(fs.readFileSync(process.argv[4]));
const server = http2.createSecureServer({
  requestCert: !!expected,
  rejectUnauthorized: false,
  cert: fs.readFileSync(process.argv[2]),
  key: fs.readFileSync(process.argv[3]),
  allowHTTP1: true,
});

let connections = 0;
server.on('secureConnection', (socket) => {
  const peer = expected && socket.getPeerCertificate();
  if (!expected || (peer && peer.raw && peer.raw.equals(expected.raw))) {
    ++connections;
  }
});

let input = '';
process.stdin.on('data', (chunk) => {
  input += chunk;
  let nl;
  while ((nl = input.indexOf('\n')) >= 0) {
    const cmd = input.slice(0, nl).trim();
    input = input.slice(nl + 1);
    if (cmd === 'COUNT') {
      process.stdout.write('CONNECTIONS ' + connections + '\n');
    }
  }
});

server.on('request', (req, res) => {
  res.writeHead(200, { 'content-type': 'text/html' });
  res.end('<html><body>index</body></html>');
});

const bindPort = process.argv[5] ? Number(process.argv[5]) : 0;
server.listen(bindPort, '127.0.0.1', () => {
  process.stdout.write('READY ' + server.address().port + '\n');
});

process.on('SIGTERM', () => {
  server.close();
  process.exit(0);
});
