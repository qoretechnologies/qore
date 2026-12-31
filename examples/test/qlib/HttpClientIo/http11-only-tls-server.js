#!/usr/bin/env node
// http11-only-tls-server.js
// Copyright 2026 Qore Technologies, s.r.o.
// A TLS server that only speaks HTTP/1.1 and only negotiates ALPN "http/1.1": a client that offers "h2" alone gets a
// no_application_protocol alert, as from nginx on an "ssl" listener without "http2 on".  Answers every request with
// 200 and "<protocol> ok" ("http/1.1 ok" over HTTP/1.1) and closes an HTTP/1.1 connection after each response, so that
// every request needs a TLS handshake of its own.  Prints "READY <port>" when it listens (on a port that the system
// chooses).
// Commands on stdin, one per line, each answered with one line on stdout:
// - "count": "COUNT <refused> <completed> <failed>": the number of TLS handshakes that the server refused with the
//   no_application_protocol alert, that completed, and that the client ended with an alert of its own (as for a
//   certificate that it does not trust); an HTTP/1.1 connection that offers no ALPN protocols is counted when its
//   handshake completes or fails
// - "h2": "H2", from now on the server also negotiates "h2" (a server that later supports HTTP/2)
// Usage: http11-only-tls-server.js <cert.pem> <key.pem> [port]

'use strict';

const fs = require('fs');
const http2 = require('http2');
const readline = require('readline');

if (process.argv.length < 4) {
  console.error('Usage: http11-only-tls-server.js <cert.pem> <key.pem> [port]');
  process.exit(2);
}

let refused = 0;
let completed = 0;
let failed = 0;
let offerH2 = false;

// ALPNCallback (node >= 18.18 and 20.0) refuses a client that does not offer http/1.1 with the no_application_protocol
// alert (RFC 7301 section 3.2); with ALPNProtocols alone, some node versions (e.g. 18.17) complete the handshake without
// ALPN instead, which the test detects and skips
const server = http2.createSecureServer({
  cert: fs.readFileSync(process.argv[2]),
  key: fs.readFileSync(process.argv[3]),
  allowHTTP1: true,
  ALPNCallback: ({ protocols }) => {
    if (offerH2 && protocols.includes('h2')) {
      return 'h2';
    }
    if (protocols.includes('http/1.1')) {
      return 'http/1.1';
    }
    ++refused;
    return undefined;
  },
}, (req, res) => {
  if (req.httpVersionMajor === 2) {
    res.writeHead(200, { 'content-type': 'text/plain' });
    res.end('h2 ok');
    return;
  }
  res.writeHead(200, { 'content-type': 'text/plain', 'connection': 'close' });
  res.end('http/1.1 ok');
});

server.on('secureConnection', () => {
  ++completed;
});

// the handshakes that the server refused are counted above; other errors of a handshake are the client's
server.on('tlsClientError', (err) => {
  if (!/no.application.protocol/i.test(String(err && (err.code + ' ' + err.message)))) {
    ++failed;
  }
});

server.listen(Number(process.argv[4] || 0), '127.0.0.1', () => {
  process.stdout.write('READY ' + server.address().port + '\n');
});

readline.createInterface({ input: process.stdin }).on('line', (line) => {
  const cmd = line.trim();
  if (cmd === 'count') {
    process.stdout.write('COUNT ' + refused + ' ' + completed + ' ' + failed + '\n');
  } else if (cmd === 'h2') {
    offerH2 = true;
    process.stdout.write('H2\n');
  } else {
    process.stdout.write('ERROR unknown command ' + cmd + '\n');
  }
});

process.on('SIGTERM', () => {
  server.close();
  process.exit(0);
});
