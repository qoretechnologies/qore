#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%new-style
%enable-all-warnings
%require-types
%strict-args

class FtpServer {
    public {
        #! Certificate and key used for FTPS (AUTH TLS) and for PROT P data connections
        /** self-signed; the same fixture certificate the socket and HTTP tests use
        */
        const TestCert = "-----BEGIN PRIVATE KEY-----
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
WkEP9QjmvU4tYxLvhP6peBr7PhLJ66A=
-----END PRIVATE KEY-----
-----BEGIN CERTIFICATE-----
MIIFhTCCA22gAwIBAgIUWg3AaxJ1kKrhwH7TTcGh3Z0yPEwwDQYJKoZIhvcNAQEL
BQAwUTELMAkGA1UEBhMCQ1oxEzARBgNVBAgMClNvbWUtU3RhdGUxDzANBgNVBAcM
BlByYWd1ZTENMAsGA1UECgwEUW9yZTENMAsGA1UEAwwEUW9yZTAgFw0yMDAxMzEw
NjEyMzVaGA8yMTIwMDEwNzA2MTIzNVowUTELMAkGA1UEBhMCQ1oxEzARBgNVBAgM
ClNvbWUtU3RhdGUxDzANBgNVBAcMBlByYWd1ZTENMAsGA1UECgwEUW9yZTENMAsG
A1UEAwwEUW9yZTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAOaVbGYM
fxHEaq0WXutG8DveHNsw6mymmdi45d9m0CD6M7b8c+0Kt7uyyMtuTqHV9SdJ2zJO
7mEAVgsmaJveLqn3vKjHw8ev3tcH0+4TdN9Dt5ym0dihkLrcfkdW5eSrdLXdNGY3
o2+A6wdA62yGV7LJtz6f+3tZeMoqAVRLS///byr8koQ1SinmEGZUxaJJLUIbGm8N
SBSTxW2CdtC2GsHoVF1GYBDwxx8x9gPEM8qAnyVlYl/Z0oU4GSLamtqUnlmxXTRS
xdhteYVHUSF/mjNMreSv9sG49PFG0BNgaUi4tAIoyxEf9Ro+aWLZVwNkcOxlh4d8
bVgHCeonLXN16UuvJO8oap4YKOb0yyVa1YzMFU/G8bfWpXc0771FXVwFUNFTyUXc
C+OrN6UsHXgrxNyWiKaxkbUjCMKn2tx6O5AQ/cGEq6OeVOBZojhiWIR9CKHQOCTW
gfKMg2B8Yu+VtjLFUoNwD7VC+rp/xo456CrYylAfewYU5ZPWIk+GYH133UwVZs1L
MZvgs7h0WYYY9ebMpTbLXLkrJypNTYF2aoo6Oc/54LdFhQQA3SRfHJSdeydz4PjZ
HTT4hj7AG7X/CU8uzHHE1a5McdnLWfFY/3wbu5mz86tMbnQY5yXKML+wCAa95hAc
qaFrb5CXAHhGeZl4GEvdRLUZUwU+M+omDSu5AgMBAAGjUzBRMB0GA1UdDgQWBBTS
O+Koh2q4QJgVnFud2cW0n2hxjzAfBgNVHSMEGDAWgBTSO+Koh2q4QJgVnFud2cW0
n2hxjzAPBgNVHRMBAf8EBTADAQH/MA0GCSqGSIb3DQEBCwUAA4ICAQC0n27EM59I
5fa6vuSvSFpD0yV0YLsPD6P6Qr+WnosgZD1E7Vs84OT1p/QmHHMbzFzAlzRN050C
FvUNZNYeGGmj+sPrXhc15FI7GKYY5HrF75YQAPfZ0p4kB6VZQA/Y+5t/7dM7tUUQ
KuIP4KKpSdFrnEH2LQ9xO8LwBRum/2yhOU00GuO/M2wQFmDlWnDE4OphpJCW5zHd
+vDWcvnhFr30IHyBNMxau5ad8vnceHX1WmwQW95zeGQ8sQNxtCjRa/05KnjgnPtj
Dk9FCsB2Iw35Ebfk6gO9K78cKxAYGcWyKaHfN0Okt0uyLZAd88ogAspM2DB0VbGe
DnunO/56PjlwRb2oFVltRGioo1HnLJCtUOAaFc1KOlQ/4xqWlSoQ9a1oUtjRrZjP
H960K/rqBYhDQi/TrdpIRSQheS7zIR+quqcSJPSqxn4r/TEVx/8APm0FSF8p0T56
Ps1yVuAUWSVAJ0JivVlJTnG6aQ1h1xHCDnvW5PSG0bL0sqeSYZ4Gt55LWaqWToo9
qibte1W+dyK5IZEpk3f081N6GegIv+ulzcdcedp4oRCtaOUBziqSlZqXXkoiFyQ4
P1CvlJwL79QntIvjfC5nRMHwMy2wE6Eqt57sFlUnvD25CbbX/TNDSNqXhXQbYaCZ
I45SPdad6fpziP1EtT5rfrC0ZH7cMU8edg==
-----END CERTIFICATE-----";
    }

    private {
        Socket s();
        *string client_pid_file;
        Counter cnt();
        bool quit;
        int verbose;
        hash broken;
        bool get_empty;

        TmpDir t;

        string pwd = "/";

        bool direct;

        #! the certificate and the key of the control connection
        string tls_cert = TestCert;
        string tls_key = TestCert;
        #! the certificate and the key of the data connections, if they are others than those of the control connection
        *string data_tls_cert;
        *string data_tls_key;

        #! if True, EPSV is refused so clients must fall back to PASV
        bool no_epsv;
        #! refuse REST, as servers that cannot restart transfers do
        bool no_rest;
        #! refuse every login (530 to PASS)
        bool reject_login;
        #! if set, the only login that is accepted, as a hash with "user" and "pass" keys
        *hash<auto> login;
        #! answer MDTM and SIZE for a directory too, as some servers do (see setDirStat())
        bool dir_stat;
        bool machine_listings;
        bool malformed_facts;
        #! the order of the entries of a listing: 0 = the file system's, 1 = by name, 2 = by name descending
        int list_order;
        #! the format of the long listing (LIST): "unix", "dos", "eplf" or "refused" (see setListFormat())
        string list_format = "unix";
        #! the commands and names that are refused with 550, as command -> name -> True (see setRefused())
        hash<string, hash<string, bool>> refused;
        #! called with each command of all clients, if set (see setCommandHook())
        *code command_hook;
        #! if True, SIZE in ASCII mode (transfer_type != "I") is refused with 550 like stock pyftpdlib (qore#9356)
        bool refuse_size_in_ascii = False;
        #! called when the control connection of a client has ended (see setSessionEndHook())
        *code<nothing()> session_end_hook;
        #! optional override reply for SIZE as {"code": int, "msg": string} (qore#9356)
        *hash<auto> size_reply_override;

        #! names listed as regular files in addition to the files of the directory (see setListedNames())
        list<string> listed_names = ();
        #! True if these names are listed before the files of the directory
        bool listed_first = False;
        #! the text before each name in the answers to NLST (see setNlstPrefix())
        string nlst_prefix = "";
        const PollInterval = 250ms;

        #! the number of bytes that are read at once from a device
        const DeviceBlockSize = 16384;
    }

    private bool isSocketDisconnectError(hash<ExceptionInfo> ex, string io_err) {
        if (ex.err == "SOCKET-NOT-OPEN" || ex.err == "SOCKET-CLOSED") {
            return True;
        }
        if (ex.err != io_err) {
            return False;
        }
        return ex.arg == ECONNRESET || ex.arg == ECONNABORTED || ex.arg == EPIPE;
    }

    constructor(int port, int verbose = 0, string address = "localhost", *string pid_file) {
        client_pid_file = pid_file;
        self.verbose = verbose;
        s.bindINET(address, port.toString(), True);
        if (s.listen()) {
            throw "FTPSERVER-ERROR", strerror();
        }
        if (verbose > 1) {
            printf("FTP server bound and listening on %s:%d\n", address, s.getSocketInfo().port);
        }
        cnt.inc();
        background listener();
    }

    setFs() {
        t = new TmpDir();
    }

    setDirect() {
        direct = True;
    }

    #! Refuse EPSV, so that clients preferring it must fall back to PASV
    /** Real servers that predate RFC 2428 answer EPSV with a 5xx; this makes the fallback reachable.
    */
    setNoEpsv(bool v = True) {
        no_epsv = v;
    }

    #! Sets the certificates of the server for FTPS
    /** @param cert the certificate of the server
        @param key the key of the certificate
        @param data_cert the certificate for the data connections, if it is another one
        @param data_key the key of \a data_cert
    */
    setTlsCertificate(string cert, string key, *string data_cert, *string data_key) {
        tls_cert = cert;
        tls_key = key;
        data_tls_cert = data_cert;
        data_tls_key = data_key;
    }

    #! Makes the server side of the TLS handshake of a data connection
    private upgradeDataConnection(Socket ns) {
        ns.setCertificate(data_tls_cert ?? tls_cert);
        ns.setPrivateKey(data_tls_key ?? tls_key);
        ns.upgradeServerToSSL();
    }

    #! Starts TLS on an active-mode data connection; the server is the TLS server here too (RFC 4217, 7)
    /** Called after the 150 reply: a client may wait for it before it accepts the data connection.

        @return @ref False if the client refused the TLS connection
    */
    private bool upgradeActive(Socket data) {
        try {
            upgradeDataConnection(data);
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (!isSocketDisconnectError(ex, "SOCKET-SSL-ERROR") && ex.err != "SOCKET-SSL-ERROR") {
                rethrow;
            }
        }
        data.close();
        return False;
    }

    #! Refuse REST, so that a client restarting a transfer gets an error
    setNoRest(bool v = True) {
        no_rest = v;
    }

    #! Refuse every login, so that a client cannot connect until it is cleared
    setRejectLogin(bool v = True) {
        reject_login = v;
    }

    #! Accept only the given login, so that a test can check the credentials that a client logs in with
    setLogin(string user, string pass) {
        login = {"user": user, "pass": pass};
    }

    #! Answer MDTM and SIZE for a directory too, with its modification time and size
    /** RFC 3659 defines MDTM and SIZE for files, and by default the server answers them with 550 for anything that
        is not a regular file, but some real servers answer them for a directory too
    */
    setDirStat(bool v = True) {
        dir_stat = v;
    }

    #! Enables the optional MLST and MLSD commands and advertises them in FEAT
    setMachineListings(bool enabled = True, bool malformed = False) {
        machine_listings = enabled;
        malformed_facts = malformed;
    }

    #! Sets the order of the entries of a listing (LIST and NLST)
    /** @param order 0: the order of the file system (the default), 1: by name, 2: by name descending
    */
    setListOrder(int order) {
        list_order = order;
    }

    #! Sets the format of the long listing (LIST)
    /** @param fmt \c "unix": the <tt>ls -l</tt> format (the default), \c "dos": the DOS (IIS) format, \c "eplf":
        the EPLF format (a format that clients may not recognize), \c "refused": LIST is answered with 502
    */
    setListFormat(string fmt) {
        list_format = fmt;
    }

    #! Lists the given names as regular files too, in the answers to \c NLST, \c MLSD and \c LIST in the UNIX format
    /** No such files need to exist

        @param names the names
        @param first if @ref True, the names are listed before the files of the directory
    */
    setListedNames(list<string> names, bool first = False) {
        listed_names = names;
        listed_first = first;
    }

    #! Puts the given text before each name in the answers to \c NLST, as a server that answers with paths does
    setNlstPrefix(string prefix) {
        nlst_prefix = prefix;
    }

    #! Calls the given code with each command that a client sends, before the command is executed
    setCommandHook(code command_hook) {
        self.command_hook = command_hook;
    }

    #! Answers a command for the file with the given name (in any directory) with 550, as for a file that cannot be read
    /** @param cmd \c "RETR", \c "STOR", \c "MDTM" or \c "SIZE"
        @param name the name of the file
    */
    setRefused(string cmd, string name) {
        refused{cmd}{name} = True;
    }

    #! Answers every command normally again (see setRefused())
    clearRefused() {
        refused = {};
    }

    #! Refuses SIZE with 550 when the session's transfer type is not binary (TYPE I), as stock pyftpdlib does (qore#9356)
    setRefuseSizeInAscii(bool v = True) {
        refuse_size_in_ascii = v;
    }

    #! Calls the given code when the control connection of a client has ended
    setSessionEndHook(*code<nothing()> session_end_hook) {
        self.session_end_hook = session_end_hook;
    }

    #! Overrides every SIZE response with the given code and message (qore#9356)
    setSizeReply(int code, string msg) {
        size_reply_override = {"code": code, "msg": msg};
    }

    #! Clears any SIZE response override (see setSizeReply())
    clearSizeReply() {
        remove size_reply_override;
    }

    *string getLocalDir() {
        if (t) {
            return t.path;
        }
    }

    shutdown() {
        quit = True;
        # Closing the listener wakes accept() without waiting for the next poll.
        s.close();
        cnt.waitForZero();
    }

    # qget runs in its own process. Both control and passive data sockets must belong to the same test.
    private bool foreignPeer(Socket ns) {
        if (client_pid_file) {
            if (!is_file(client_pid_file)) {
                ns.close();
                return True;
            }
            return TestConnectionCount::rejectForeign(ns, ReadOnlyFile::readTextFile(client_pid_file).toInt());
        }
        return TestConnectionCount::rejectForeign(ns);
    }

    private listener() {
        on_exit cnt.dec();

        while (!quit) {
            Socket ns;
            try {
                ns = s.accept();
            } catch (hash<ExceptionInfo> ex) {
                if (quit && (ex.err == "SOCKET-CLOSED" || ex.err == "SOCKET-NOT-OPEN")) {
                    return;
                }
                rethrow;
            }
            if (!foreignPeer(ns)) {
                cnt.inc();
                background connectionThread(ns);
            }
        }
    }

    private ftpSend(Socket ns, int code, string msg) {
        string str = sprintf("%d %s\r\n", code, vsprintf(msg, argv));
        if (verbose > 2)
            printf("FTP > %s", str);
        try {
            ns.send(str);
        } catch (hash<ExceptionInfo> ex) {
            # Client disconnected before we could reply — swallow the same
            # errors ftpGetCommand() treats as clean shutdown.  Prevents
            # an unhandled background-thread exception when the test races
            # the client-side close against a pending server reply.
            if (isSocketDisconnectError(ex, "SOCKET-SEND-ERROR")) {
                return;
            }
            rethrow;
        }
    }

    private string ftpGetCommand(Socket ns) {
        string str;
        while (True) {
            if (quit)
                return "";
            try {
                string c = ns.recv(1, PollInterval);
                if (c == "")
                    return "";
                str += c;
                if (c == "\n")
                    break;
            } catch (hash<ExceptionInfo> ex) {
                if (isSocketDisconnectError(ex, "SOCKET-RECV-ERROR"))
                    return "";
                if (ex.err != "SOCKET-TIMEOUT")
                    rethrow;
            }
        }
        trim str;
        if (verbose > 2)
            printf("FTP < %s\n", str);
        if (command_hook) {
            command_hook(str);
        }
        return str;
    }

    private connectionThread(Socket ns) {
        on_exit cnt.dec();
        on_exit if (session_end_hook) {
            session_end_hook();
        }

        #! True once PROT P has been negotiated, so data connections must be TLS too
        bool prot_p;

        # output banner
        ftpSend(ns, 220, "Qore FtpClient Test Fake FTP Server");

        *string user;
        *string pass;

        # wait for user; an FTPS client secures the control channel with AUTH TLS and negotiates data
        # channel protection with PBSZ/PROT first, all before it logs in.  A plaintext client simply
        # never sends any of them, which is why they need no server-side switch.
        while (True) {
            string cmd = ftpGetCommand(ns);
            if (quit || cmd == "")
                return;
            if (cmd =~ /^AUTH /i) {
                *string arg = (cmd =~ x/^AUTH (.*)$/i)[0];
                if (arg !~ /^(TLS|TLS-C|SSL)$/i) {
                    ftpSend(ns, 504, "Auth type %y not supported.", arg);
                    continue;
                }
                # the 234 goes out in the clear; the handshake follows immediately on the same socket
                ftpSend(ns, 234, "Proceed with negotiation.");
                try {
                    ns.setCertificate(tls_cert);
                    ns.setPrivateKey(tls_key);
                    ns.upgradeServerToSSL();
                } catch (hash<ExceptionInfo> ex) {
                    # a client that refuses the certificate ends the handshake with a TLS error
                    if (isSocketDisconnectError(ex, "SOCKET-SSL-ERROR") || ex.err == "SOCKET-SSL-ERROR") {
                        return;
                    }
                    rethrow;
                }
                continue;
            }
            if (cmd =~ /^PBSZ /i) {
                # only PBSZ 0 is meaningful over TLS
                ftpSend(ns, 200, "PBSZ set to 0.");
                continue;
            }
            if (cmd =~ /^PROT /i) {
                *string arg = (cmd =~ x/^PROT (.*)$/i)[0];
                switch (arg.upr()) {
                    case "P":
                        prot_p = True;
                        ftpSend(ns, 200, "PROT now Private.");
                        break;
                    case "C":
                        prot_p = False;
                        ftpSend(ns, 200, "PROT now Clear.");
                        break;
                    default:
                        ftpSend(ns, 504, "PROT level %y not supported.", arg);
                        break;
                }
                continue;
            }
            if (cmd !~ /^USER \w+/i) {
                ftpSend(ns, 530, "Please login with USER and PASS.");
                continue;
            }
            user = (cmd =~ x/^USER (.*)$/i)[0];
            break;
        }
        ftpSend(ns, 331, "Please specify the password.");
        # wait for pass
        while (True) {
            string cmd = ftpGetCommand(ns);
            if (quit || cmd == "")
                return;
            if (cmd !~ /^PASS \w+/i) {
                ftpSend(ns, 530, "Please login with USER and PASS.");
                continue;
            }
            pass = (cmd =~ x/^PASS (.*)$/i)[0];
            break;
        }
        if (reject_login || (login && (user != login.user || pass != login.pass))) {
            ftpSend(ns, 530, "Login incorrect.");
            return;
        }
        ftpSend(ns, 230, "Login successful.");

        Socket data();
        Counter dcnt();
        bool dataquit;
        *bool upload;

        # port data connection pending
        hash<auto> port_info;

        # the offset given with REST for the next transfer
        int rest_offset = 0;

        # source path saved by RNFR for a following RNTO
        *string rename_from;

        # per-connection transfer type: RFC 959 default is ASCII ("A")
        string transfer_type = "A";

        while (True) {
            string cmd = ftpGetCommand(ns);
            if (quit || cmd == "")
                break;

            if (cmd == "FEAT" && machine_listings) {
                ns.send("211-Features\r\n mLsT Type*;Size*;Modify*;Perm*;\r\n UTF8\r\n211 End\r\n");
                continue;
            }
            if (machine_listings && cmd =~ /^MLST(?: |$)/i) {
                string name = (cmd =~ x/^MLST (.+)$/i)[0] ?? ".";
                if (*hash<StatInfo> info = hstat(getPath(name))) {
                    ns.send("250-Listing\r\n " + machineEntry(name, info) + "250 End\r\n");
                } else {
                    ftpSend(ns, 550, "Path unavailable");
                }
                continue;
            }

            if (cmd =~ /^EPSV$/i) {
                if (no_epsv) {
                    ftpSend(ns, 502, "Command not implemented.");
                    continue;
                }
                remove port_info;
                termWaitData(data, dcnt, \dataquit);
                upload = NOTHING;
                doEpsv(ns, \data, dcnt, \dataquit, \upload, prot_p);
                continue;
            }

            if (cmd =~ /^PASV$/i) {
                remove port_info;
                termWaitData(data, dcnt, \dataquit);
                upload = NOTHING;
                doPasv(ns, \data, dcnt, \dataquit, \upload, prot_p);
                continue;
            }

            if (cmd =~ /^PORT .+$/i) {
                string arg = (cmd =~ x/PORT (.+)$/i)[0];
                termWaitData(data, dcnt, \dataquit);
                doPort(ns, arg, \port_info);
                continue;
            }

            if (cmd =~ /^QUIT$/i) {
                ftpSend(ns, 221, "Goodbye.");
                break;
            }

            if (cmd =~ /^TYPE /i) {
                *string arg = (cmd =~ x/^TYPE (.*)$/i)[0];
                if (arg == "A") {
                    transfer_type = "A";
                    ftpSend(ns, 200, "Switching to Text mode.");
                } else if (arg != "I") {
                    ftpSend(ns, 500, "Unrecognised TYPE command %y.", arg);
                } else {
                    transfer_type = "I";
                    ftpSend(ns, 200, "Switching to Binary mode.");
                }
                continue;
            }

            if (cmd =~ /^STOR .+$/i) {
                string file = (cmd =~ x/^STOR (.+)$/i)[0];
                bool start_tls = False;
                if (!data.isOpen()) {
                    if (port_info) {
                        if (broken.PORT) {
                            continue;
                        }
                        # connect to the remote socket
                        data.connectINET(port_info.ip, port_info.port, 10s);
                        start_tls = prot_p ?? False;
                    } else {
                        ftpSend(ns, 425, "Use EPASV first.");
                        continue;
                    }
                }
                if (refused.STOR{basename(file)}) {
                    ftpSend(ns, 550, "Failed to open file %y.", file);
                    termWaitData(data, dcnt, \dataquit);
                    if (data.isOpen()) {
                        data.close();
                    }
                    continue;
                }
                # Poll for data-accept completion; abort on shutdown so
                # serv.shutdown() doesn't hang when the client never
                # opens the data connection (e.g. after a failed put).
                upload = True;
                while (dcnt.getCount() > 0) {
                    if (quit) {
                        dataquit = True;
                    }
                    dcnt.waitForZero(PollInterval);
                }
                if (quit) {
                    return;
                }
                ftpSend(ns, 150, "Opening BINARY mode data connection for %s.", file);
                if (start_tls && !upgradeActive(data)) {
                    ftpSend(ns, 425, "The TLS data connection was refused.");
                    continue;
                }

                if (doBroken("stor", data))
                    break;

                OutputStream f;
                if (t) {
                    f = new FileOutputStream(t.path + DirSep + file);
                } else {
                    f = new BinaryOutputStream();
                }
                # read all data from data connection until closed
                data.recvToOutputStream(f, -1);
                data.close();
                ftpSend(ns, 226, "Transfer completed.");
                continue;
            }

            if (cmd =~ /^REST /i) {
                *string off = (cmd =~ x/^REST ([0-9]+)$/i)[0];
                if (no_rest) {
                    ftpSend(ns, 502, "Command not implemented.");
                } else if (!off) {
                    ftpSend(ns, 501, "Invalid REST argument.");
                } else {
                    rest_offset = off.toInt();
                    ftpSend(ns, 350, "Restarting at %d.", rest_offset);
                }
                continue;
            }

            if (cmd =~ /^RETR .+$/i) {
                string file = (cmd =~ x/^RETR (.+)$/i)[0];
                # the restart offset applies to this transfer only
                int offset = rest_offset;
                rest_offset = 0;
                bool start_tls = False;
                if (!data.isOpen()) {
                    if (port_info) {
                        # active mode: connect to the address given with PORT
                        data.connectINET(port_info.ip, port_info.port, 10s);
                        start_tls = prot_p ?? False;
                    } else {
                        ftpSend(ns, 425, "Use EPASV first.");
                        continue;
                    }
                }

                *string send_path = resolveLocalPath(file);
                if (refused.RETR{basename(file)} || (!send_path && (t || direct))) {
                    # a filesystem-backed server refuses a file it cannot open *before* the transfer
                    # starts, and never sends the 150; without a local filesystem configured the server
                    # has no way to know a name is bad, so it serves canned data for any name
                    ftpSend(ns, 550, "Failed to open file %y.", file);
                    # the data channel advertised for this transfer will never carry anything: retire it
                    # here, so the next EPSV/PASV binds a fresh socket and no accept thread is left behind
                    termWaitData(data, dcnt, \dataquit);
                    if (data.isOpen()) {
                        data.close();
                    }
                    continue;
                }

                upload = False;
                while (dcnt.getCount() > 0) {
                    if (quit) {
                        dataquit = True;
                    }
                    dcnt.waitForZero(PollInterval);
                }
                if (quit) {
                    return;
                }
                ftpSend(ns, 150, "Opening BINARY mode data connection for %s.", file);
                if (start_tls && !upgradeActive(data)) {
                    ftpSend(ns, 425, "The TLS data connection was refused.");
                    continue;
                }

                if (doBroken("retr", data))
                    break;

                try {
                    if (send_path) {
                        if (offset) {
                            data.send(ReadOnlyFile::readBinaryFile(send_path).substr(offset));
                        } else if (hstat(send_path).type == "CHARACTER-DEVICE") {
                            # a device such as /dev/zero has no end: its data are sent until the client closes the
                            # connection.  They are read with waiting reads, as poll(2) refuses devices on macOS
                            ReadOnlyFile f(send_path);
                            while (True) {
                                data.send(f.readBinary(DeviceBlockSize));
                            }
                        } else {
                            data.sendFromInputStream(new FileInputStream(send_path));
                        }
                    } else if (!get_empty) {
                        # write a bunch of data and then exit
                        if (offset) {
                            data.send(strmul("testing abcdefghijklmnopqrstuvwxyz 0123456789\n", 200).substr(offset));
                        } else {
                            # in several pieces, but few: each one costs a system call and a thread switch
                            for (int i = 0; i < 10; ++i) {
                                data.send(strmul("testing abcdefghijklmnopqrstuvwxyz 0123456789\n", 20));
                            }
                        }
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # the client closed the data connection, as a client that aborts a transfer does, or the file could
                    # not be read; the message tells which one it was
                    printf("RETR aborted: %s: %s\n", ex.err, ex.desc);
                    data.close();
                    ftpSend(ns, 426, "Connection closed; transfer aborted.");
                    continue;
                }

                data.close();
                ftpSend(ns, 226, "Transfer completed.");
                continue;
            }

            bool mlsd = machine_listings && cmd =~ /^MLSD(?: |$)/i;
            if (mlsd || cmd =~ /^(LIST|NLST)/i) {
                # a real server answers both: LIST with a long listing, NLST with bare names
                bool long_list = cmd =~ /^LIST/i;
                string dir_path = mlsd && cmd =~ /^MLSD /i ? getPath((cmd =~ x/^MLSD (.+)$/i)[0]) : pwd ?? "";
                if ((long_list && list_format == "refused") || (mlsd && !is_dir(dir_path))) {
                    if (mlsd) {
                        ftpSend(ns, 550, "Directory unavailable");
                    } else {
                        ftpSend(ns, 502, "LIST not implemented.");
                    }
                    # the data channel advertised for this listing will never carry anything
                    termWaitData(data, dcnt, \dataquit);
                    if (data.isOpen()) {
                        data.close();
                    }
                    continue;
                }
                bool start_tls = False;
                if (!data.isOpen()) {
                    if (port_info) {
                        # active mode: connect to the address given with PORT
                        data.connectINET(port_info.ip, port_info.port, 10s);
                        start_tls = prot_p ?? False;
                    } else {
                        ftpSend(ns, 425, "Use EPASV first.");
                        continue;
                    }
                }
                upload = False;
                while (dcnt.getCount() > 0) {
                    if (quit) {
                        dataquit = True;
                    }
                    dcnt.waitForZero(PollInterval);
                }
                if (quit) {
                    return;
                }
                ftpSend(ns, 150, "Here comes the directory listing.");
                if (start_tls && !upgradeActive(data)) {
                    ftpSend(ns, 425, "The TLS data connection was refused.");
                    continue;
                }

                if (doBroken(long_list ? "list" : "nlst", data))
                    break;

                #printf("get: empty %y\n", get_empty);
                if (!get_empty && !pwd) {
                    # write a bunch of data and then exit
                    for (int i = 0; i < 200; ++i)
                        data.send(sprintf("drwxr-xr-x    2 0        0            4096 Jul 08  2016 pub_%s\n", get_random_string(5)));
                } else if (dir_path) {
                    Dir dir();
                    dir.chdir(dir_path);
                    list<hash<DirStatInfo>> files = dir.listInfo(regex: ".*");
                    if (list_order) {
                        code sorter = int sub (hash<DirStatInfo> l, hash<DirStatInfo> r) {
                            return l.name <=> r.name;
                        };
                        files = list_order == 1 ? sort(files, sorter) : sort_descending(files, sorter);
                    }
                    # an empty directory has an empty listing
                    string result = "";
                    string listed = "";
                    if (mlsd) {
                        map result += machineEntry($1.name, $1), files;
                        map listed += sprintf("Type=file;Size=1;Perm=r; %s\r\n", $1), listed_names;
                    } else if (long_list) {
                        switch (list_format) {
                            case "dos":
                                map result += sprintf("%s %-14s %s\r\n", $1.mtime.format("MM-DD-YY  HH:mm"),
                                    $1.type == "DIRECTORY" ? "<DIR>" : $1.size.toString(), $1.name), files;
                                break;
                            case "eplf":
                                map result += sprintf("+%sm%d,\t%s\r\n", $1.type == "DIRECTORY" ? "/,"
                                    : sprintf("r,s%d,", $1.size), $1.mtime.getEpochSeconds(), $1.name), files;
                                break;
                            default:
                                map result += sprintf("%s %4d %-8d %-8d %12d %s %s\r\n", $1.perm, $1.nlink,
                                    $1.uid, $1.gid, $1.size, $1.mtime.format("Mon DD YYYY"), $1.name), files;
                                map listed += "-rw-r--r--    1 0        0               1 Jul 08 2016 " + $1 + "\r\n",
                                    listed_names;
                                break;
                        }
                    } else {
                        map result += nlst_prefix + $1.name + "\r\n", files;
                        map listed += $1 + "\r\n", listed_names;
                    }
                    result = listed_first ? listed + result : result + listed;
                    data.send(result);
                }

                data.close();
                ftpSend(ns, 226, "Directory send OK.");
                continue;
            }

            if (cmd =~ /^PWD/i) {
                # the name is quoted, and a quote in it is doubled (RFC 959, appendix II)
                string dir = pwd ?? "/";
                dir =~ s/"/""/g;
                ftpSend(ns, 257, "\"%s\" is the current directory", dir);
                continue;
            }

            if (cmd =~ /^CWD/i) {
                string dir = (cmd =~ x/^CWD (.+)$/i)[0];
                string path = getPath(dir);

                if (!is_dir(path)) {
                    ftpSend(ns, 550, "Failed to change directory to %y: %s", path, strerror());
                } else {
                    ftpSend(ns, 250, "Okay.");
                    pwd = dir;
                }
                continue;
            }

            if (cmd =~ /^MKD/i) {
                string dir = (cmd =~ x/^MKD (.+)$/i)[0];
                string path = getPath(dir);

                if (mkdir(path, 0755, True)) {
                    ftpSend(ns, 550, "Failed to make directory " + dir);
                } else {
                    ftpSend(ns, 250, "Okay.");
                }
                continue;
            }

            if (cmd =~ /^RMD/i) {
                string dir = (cmd =~ x/^RMD (.+)$/i)[0];
                string path = getPath(dir);

                if (rmdir(path)) {
                    ftpSend(ns, 550, "Failed to remove directory " + dir);
                } else {
                    ftpSend(ns, 250, "Okay.");
                }
                continue;
            }

            if (cmd =~ /^MDTM/i) {
                string file_name = (cmd =~ x/^MDTM (.+)$/i)[0];
                # printf("FILE_NAME: %y\n", file_name);
                string path = getPath(file_name);

                # like most real servers (RFC 3659 sections 3 and 4), only a regular file has a modification time
                # and a size, unless setDirStat() was called
                *hash<StatInfo> info = refused.MDTM{basename(file_name)} ? NOTHING
                    : (dir_stat ? hstat(path) : getFileInfo(path));
                if (!info) {
                    ftpSend(ns, 550, "Failed to retrieve modified date for %s: %s", path, exists hstat(path)
                        ? "not a regular file" : strerror());
                } else {
                    ftpSend(ns, 250, info.mtime.toString());
                }
                continue;
            }

            if (cmd =~ /^SIZE/i) {
                if (size_reply_override) {
                    ftpSend(ns, size_reply_override.code, size_reply_override.msg);
                    continue;
                }
                if (refuse_size_in_ascii && transfer_type != "I") {
                    ftpSend(ns, 550, "SIZE not allowed in ASCII mode");
                    continue;
                }
                string file_name = (cmd =~ x/^SIZE (.+)$/i)[0];
                # printf("FILE_NAME: %y\n", file_name);
                string path = getPath(file_name);

                *hash<StatInfo> info = refused.SIZE{basename(file_name)} ? NOTHING
                    : (dir_stat ? hstat(path) : getFileInfo(path));
                if (!info) {
                    ftpSend(ns, 550, "Failed to retrieve size for " + file_name);
                } else {
                    ftpSend(ns, 250, info.size.toString());
                }
                continue;
            }

            if (cmd =~ /^DELE/i) {
                string file_name = (cmd =~ x/^DELE (.+)$/i)[0];
                # printf("FILE_NAME: %y\n", file_name);
                string path = getPath(file_name);

                if (refused.DELE{basename(file_name)}) {
                    ftpSend(ns, 550, "Refused to delete " + file_name);
                } else {
                    int rc = unlink(path);
                    if (rc) {
                        ftpSend(ns, 550, "Failed to delete " + file_name);
                    } else {
                        ftpSend(ns, 250, "Okay.");
                    }
                }
                continue;
            }

            if (cmd =~ /^RNFR/i) {
                string file_name = (cmd =~ x/^RNFR (.+)$/i)[0];
                string path = getPath(file_name);
                if (refused.RNFR{basename(file_name)} || !hstat(path)) {
                    remove rename_from;
                    ftpSend(ns, 550, "Failed to find " + file_name);
                } else {
                    rename_from = path;
                    ftpSend(ns, 350, "Ready for RNTO.");
                }
                continue;
            }

            if (cmd =~ /^RNTO/i) {
                string file_name = (cmd =~ x/^RNTO (.+)$/i)[0];
                if (!exists rename_from) {
                    ftpSend(ns, 503, "RNFR required first.");
                } else {
                    string from = remove rename_from;
                    string to = getPath(file_name);
                    try {
                        rename(from, to);
                        ftpSend(ns, 250, "Okay.");
                    } catch (hash<ExceptionInfo> ex) {
                        ftpSend(ns, 550, sprintf("Failed to rename: %s: %s", ex.err, ex.desc));
                    }
                }
                continue;
            }

            ftpSend(ns, 500, "Unknown command: " + cmd);
        }

        # ensure any data connections terminate
        termWaitData(data, dcnt, \dataquit);
    }

    #! Returns the local path a transfer command should read, or nothing if there is no such file
    /** Checks the configured temporary directory first, then the process working directory in direct
        mode, mirroring the order the transfer handlers used before they shared this lookup.
    */
    private *string resolveLocalPath(string file) {
        if (t) {
            string path = t.path + DirSep + file;
            if (hstat(path)) {
                return path;
            }
        }
        if (direct && hstat(file)) {
            return file;
        }
    }

    #! Returns the information of the given path if it is a regular file (or a link to one), or nothing
    private static *hash<StatInfo> getFileInfo(string path) {
        *hash<StatInfo> info = hstat(path);
        if (info.type == "REGULAR") {
            return info;
        }
    }

    private string machineEntry(string name, hash<auto> info) {
        if (malformed_facts) {
            return "Type=file;type=dir; " + name + "\r\n";
        }
        return sprintf("Type=%s;Size=%d;Modify=%s;Perm=r; %s\r\n",
            info.type == "DIRECTORY" ? "dir" : "file", info.size, gmtime(info.mtime).format("YYYYMMDDHHmmSS"), name);
    }

    #! Returns the target path
    private string getPath(string p) {
        if (absolute_path(p)) {
            return t ? t.path + DirSep + p : p;
        }
        return (t ? t.path : pwd) + DirSep + p;
    }

    private bool doBroken(string cmd, Socket data) {
        if (broken{cmd}) {
            usleep(broken{cmd});
            data.close();
            return True;
        }
        return False;
    }

    private termWaitData(Socket data, Counter dcnt, reference dataquit) {
        if (data.isOpen()) {
            dataquit = True;
            dcnt.waitForZero();
            dataquit = False;
        }
    }

    private doEpsv(Socket ns, reference data, Counter dcnt, reference dataquit, reference upload,
            bool secure_data = False) {
        # get the local address and family from the control connection to bind the data socket
        # to the same address family; this prevents a mismatch where the control connection is
        # IPv6 but the data socket is IPv4-only, which would cause the client to connect to the
        # wrong service if another process happens to be listening on the same port over IPv6
        hash<auto> ctrl_info = ns.getSocketInfo();
        string data_host = ctrl_info.address;
        int data_family = ctrl_info.family;
        # Let the kernel select an unused ephemeral port.  Guessing from a broad
        # range can select a Kubernetes NodePort: bind() succeeds locally, but
        # the client's loopback connection is then redirected by OUTPUT DNAT.
        data.bindINET(data_host, 0, True, data_family);
        int dport = data.getSocketInfo().port;
        data.listen();
        ftpSend(ns, 229, "Entering Extended Passive Mode (|||%d|)", dport);

        dcnt.inc();
        background doDataConnection(\data, dcnt, \dataquit, \upload, secure_data);
    }

    private doPasv(Socket ns, reference data, Counter dcnt, reference dataquit, reference upload,
            bool secure_data = False) {
        # bind on random port; NOTE: PASV only supports IPv4, so we can't bind on "localhost",
        # which might resolve to an IPv6 address
        data.bindINET("127.0.0.1", 0, True);
        data.listen();
        int dport = data.getSocketInfo().port;
        {
            int dport_high = dport >> 8;
            int dport_low = (dport & 0xff);
            ftpSend(ns, 227, "Entering Passive Mode (127,0,0,1,%d,%d)", dport_high, dport_low);
        }

        dcnt.inc();
        background doDataConnection(\data, dcnt, \dataquit, \upload, secure_data);
    }

    private doPort(Socket ns, string arg, reference<hash> port_info) {
        # NOTE: PORT only supports IPv4; EPRT (RFC 2428: https://tools.ietf.org/html/rfc2428)
        # adds support for IPv6
        list<string> l = arg.split(",");
        port_info = {
            "ip": l[0..3].join("."),
            "port": (l[4] << 8) + l[5].toInt(),
        };

        #printf("arg: %y ip: %y port: %y\n", arg, ip, port);

        # send reply immediately
        ftpSend(ns, 200, "PORT command successful");
    }

    # A plain FTP put can queue the whole file and close its socket before STOR even arrives.
    # Check for a live owner first, since the client can also finish during that check.
    private bool acceptPlainData(Socket ns, reference upload, reference dataquit) {
        try {
            if (TestConnectionCount::ownsClient(ns.getPeerInfo(False), ns.getSocketInfo(False))) {
                return True;
            }
            if (!TestConnectionCount::clientFinished(ns)) {
                return False;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SOCKET-NOT-OPEN" || ex.err == "SOCKET-GETPEERINFO-ERROR") {
                return False;
            }
            rethrow;
        }
        # Only a STOR on our verified control connection can use a finished sender.
        date deadline = microseconds(clock_get_monotonic_us()) + 10s;
        while (!exists upload && !quit && !dataquit && microseconds(clock_get_monotonic_us()) < deadline) {
            usleep(1ms);
        }
        return upload ?? False;
    }

    private doDataConnection(reference data, Counter dcnt, reference dataquit, reference upload,
            bool secure_data = False) {
        on_exit dcnt.dec();

        while (!dataquit) {
            *Socket ns = data.accept(PollInterval);
            if (ns) {
                if (secure_data || client_pid_file) {
                    if (foreignPeer(ns)) {
                        continue;
                    }
                } else if (!acceptPlainData(ns, \upload, \dataquit)) {
                    ns.close();
                    continue;
                }
                if (secure_data) {
                    # PROT P was negotiated: the client upgrades the data connection as soon as it
                    # connects, so the server has to meet it there or both sides wait for each other
                    try {
                        upgradeDataConnection(ns);
                    } catch (hash<ExceptionInfo> ex) {
                        # a client that gave up on the transfer leaves a half-open data connection;
                        # treat it as no connection rather than killing the connection thread
                        if (isSocketDisconnectError(ex, "SOCKET-SSL-ERROR") || ex.err == "SOCKET-SSL-ERROR") {
                            return;
                        }
                        rethrow;
                    }
                }
                data = ns;
                return;
            }
        }
    }

    int getPort() {
        return s.getSocketInfo().port;
    }

    setBroken(string cmd, timeout v) {
        broken{cmd} = v;
    }

    clearBroken() {
        delete broken;
    }

    setGetEmpty(bool v = True) {
        get_empty = v;
    }

    setPwd(string pwd) {
        self.pwd = pwd;
    }
}
