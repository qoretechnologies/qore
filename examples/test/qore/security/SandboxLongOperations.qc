# -*- mode: qore; indent-tabs-mode: nil -*-
# the cases of SandboxLongOperations-<part>.qtest: each part test runs the cases of one part (see addPartCase()), so
# that each test takes a short time, and together they run every case

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Everything that sandboxed code may use stops at the CPU time limit of the sandbox, also in the middle of an operation
/** This covers every builtin function, pseudo-method, operator and class.

    The functions and pseudo-methods are found by reflection and called with nested lists and hashes, long texts and
    long lists.  A new function is therefore called here as well, and a new class must be given a row or be named with
    those that work on no large value.

    A call passes if it ends by itself with little CPU time, or if it stops at the limit.  Only CPU time of the thread
    is measured, so other processes do not matter; the limit is requested by a timer thread that a busy machine can
    delay, so a call counts as a failure only if it fails each of a few times.
*/
class SandboxLongOperationsBase inherits QUnit::Test {
    public {
        #! how many part tests there are
        const Parts = 3;

        #! the CPU time limit of each call in milliseconds
        const CpuMs = 20;

        #! the most CPU time in milliseconds that a call which does not stop at the limit can take
        const LightMs = 1000;

        #! the most CPU time in milliseconds that a call which stops at the limit can take
        const StopMs = 2000;

        #! how often a call is made before it counts as a failure
        const Tries = 3;

        #! the memory limit: more than the values need, and less than the largest that a function can be asked for
        const MemoryBytes = 200000000;

        #! the nesting of the values that hold the same value twice in each level
        const Levels = 24;

        #! the levels of a type
        const TypeLevels = 22;

        #! the levels of a type that is only tested
        const MatchLevels = 24;

        #! the size of the long texts and lists
        const Size = 100000;

        #! the parse options of the sandboxed code: everything that a sandbox can allow without access to the host
        const SandboxPo = (PO_LOCKDOWN & ~PO_NO_THREAD_CLASSES) | PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC
            | PO_NEW_STYLE;

        #! what the operators and the classes work on: two values each, as a and b
        const Values = {
            "the same list many times": ("shared_list(1)", "shared_list(1)"),
            "lists that differ in a type": ("shared_list(1)", "shared_list(1.0)"),
            "the same hash many times": ("shared_hash()", "shared_hash()"),
            "a typed list": ("auto_cast((shared_list(1, 20), shared_list(1, 20)))", "shared_list(1)"),
            "long lists": ("numbers()", "numbers()"),
            "a long list and its reverse": ("numbers()", "(map SIZE - $1, xrange(0, SIZE))"),
            "nearly equal texts": ("text()", "strmul('a', SIZE / 2) + 'b'"),
            "equal texts": ("text()", "text()"),
            "texts of characters with two bytes": ("strmul('\u00e4', SIZE)", "strmul('\u00e4', SIZE)"),
            "binaries": ("binary(text())", "binary(text())"),
            "numbers with many digits": ("number(strmul('7', 100000))", "number(strmul('7', 100000))"),
            "lists of texts": ("(map text(), xrange(0, 100))", "(map text(), xrange(0, 100))"),
            "lists of short texts": ("(map 'k' + $1, xrange(0, SIZE))", "(map 'k' + $1, xrange(0, SIZE))"),
            "lists of hashes": ("(map {'k' + $1: $1}, xrange(0, SIZE))", "(map {'k' + $1: $1}, xrange(0, SIZE))"),
            "a list and a text": ("numbers()", "text()"),
        };

        #! the functions that make the values
        const ValueCode = "
list<auto> sub shared_list(auto first, int levels = LEVELS) {
    list<auto> l = (first, 2);
    for (int i = 0; i < levels; ++i) {
        l = (l, l);
    }
    return l;
}
auto sub shared_hash() {
    auto h = 1;
    for (int i = 0; i < LEVELS; ++i) {
        hash<auto!> x = {};
        x.a = h;
        x.b = h;
        h = x;
    }
    return h;
}
list<auto> sub numbers() { return map $1, xrange(0, SIZE); }
string sub text() { return strmul('a', SIZE); }
class C { public { auto a; auto b; } }
";

        #! the operators and statements, with the values a and b
        const Operators = (
            "a == b",
            "a != b",
            "a === b",
            "a !== b",
            "a < b",
            "a > b",
            "a <= b",
            "a >= b",
            "a <=> b",
            "a + b",
            "a - b",
            "a * b",
            "a / b",
            "a % b",
            "a & b",
            "a | b",
            "a ^ b",
            "a && b",
            "a || b",
            "!a",
            "-a",
            "~a",
            "a ? b : a",
            "a ?? b",
            "a ?* b",
            "a << 3",
            "a >> 3",
            "elements a",
            "keys a",
            "exists a",
            "a.a == b.a",
            "a[0] == b[0]",
            "a[0..100000000]",
            "a[1..]",
            "a[xrange(0, SIZE - 1)]",
            "a[map $1, xrange(0, SIZE)]",
            "a[map $1 * 2, xrange(0, SIZE / 2)]",
            "a{'a','b'}",
            "a{map 'k' + $1, xrange(0, SIZE)}",
            "map $1, a",
            "map ($1 == b), a",
            "map {'k' + $#: $1}, a",
            "map $1, a, $1 == b",
            "select a, $1 == b",
            "foldl $1 + $2, a",
            "foldr $1 + $2, a",
            "foldl ($1 == $2 ? 1 : 2), a",
            "a =~ /^(a+)+$/",
            "a =~ /(.*)(.*)(.*)b/",
            "a !~ /b/",
            "a =~ x/(a)/",
            "a =~ x/(a)/g",
            "{ auto c = a; c =~ s/a/bb/g; return c; }",
            "{ auto c = a; c =~ tr/a/b/; return c; }",
            "{ auto c = a; c += b; return c; }",
            "{ auto c = a; c -= b; return c; }",
            "{ auto c = a; c *= b; return c; }",
            "{ auto c = a; c &= b; return c; }",
            "{ auto c = a; trim c; return c; }",
            "{ auto c = a; chomp c; return c; }",
            "{ auto c = a; return splice c, 1, 2, b; }",
            "{ auto c = a; return extract c, 1, SIZE; }",
            "{ auto c = a; push c, b; return c; }",
            "{ auto c = a; unshift c, b; return c; }",
            "{ auto c = a; pop c; return c; }",
            "{ auto c = a; shift c; return c; }",
            "{ auto c = a; return remove c[0..SIZE / 2]; }",
            "{ auto c = a; return remove c[xrange(0, SIZE - 1)]; }",
            "{ auto c = a; return remove c[map $1 * 2, xrange(0, SIZE / 2)]; }",
            "{ auto c = a; delete c[map $1 * 2, xrange(0, SIZE / 2)]; return c; }",
            "{ auto c = a; return remove c{map 'k' + $1, xrange(0, SIZE)}; }",
            "{ auto c = a; return remove c{'a', 'b'}; }",
            "{ hash h = a; return h; }",
            "{ hash<auto!> h = a; h.z = b; return h; }",
            "{ list l = a; return l; }",
            "{ list<auto!> l = a; l[0] = b; return l; }",
            "{ softlist<string> l = a; return l; }",
            "{ list<string> l = cast<list<string>>(a); return l; }",
            "cast<hash<string, hash<string, auto>>>(a)",
            "cast<list<list<auto>>>(a)",
            "cast<hash>(a)",
            "cast<list>(a)",
            "{ data d = a; return d; }",
            "{ string s = a; return s; }",
            "{ softstring s = a; return s; }",
            "{ softint s = a; return s; }",
            "{ softnumber s = a; return s; }",
            "{ softdate s = a; return s; }",
            "{ foreach auto x in (a) { if (x == b) { return 1; } } }",
            "{ context (a) { if (%a == b) { return 1; } } }",
            "{ C c(); c.a = a; C d(); d.a = b; return c == d; }",
            "{ C c(); c.a = a; C d(); d.a = b; return c === d; }",
            "{ throw 'X', 'y', a; }",
            "{ hash<auto> h = {}; h{a} = b; return h; }",
            "{ return (a, b, a, b) == (b, a, b, a); }",
            "{ auto c = a; auto d = b; return \c == \d; }",
            "a instanceof hash<string, list<string>>",
            "a instanceof list<list<list<auto>>>",
            "a.size()",
            "{ auto c = a; ++c; return c; }",
            "xrange(0, SIZE) == xrange(0, SIZE)",
            "sprintf('%y', \"$a\")",
            "{ list<auto> l = map a, xrange(0, SIZE / 100); return l == l + (); }",
            "map a, xrange(0, 100)",
            "{ auto r; for (int i = 0; i < 100; ++i) { r = (r, a); } return r; }",
        );

        #! the classes that work on values which can be large
        const ClassUses = (
            "{ DataLineIterator i(a); int n = 0; while (i.next()) { ++n; } return n; }",
            "{ DataLineIterator i(a, 'aab'); int n = 0; while (i.next()) { ++n; } return n; }",
            "{ StringIterator i(a); int n = 0; while (i.next()) { ++n; } return n; }",
            "{ StringCharIterator i(a); int n = 0; while (i.next()) { ++n; } return n; }",
            "{ StringSplitIterator i(a, b); return map $1.size(), i; }",
            "{ StringSplitIterator i('a', a); return map $1.size(), i; }",
            "{ StringSplitIterator i('ab', a); return map $1.size(), i; }",
            "{ StringSplitIterator i(strmul('a', SIZE / 4) + 'b', a); return map $1.size(), i; }",
            "{ StringRegexSplitIterator i('b', a); return map $1.size(), i; }",
            "{ StringRegexSplitIterator i('a+b', a); return map $1.size(), i; }",
            "{ Regex r('(a+)+$'); return r.match(a); }",
            "{ Regex r('a*b'); return r.match(a); }",
            "{ Regex r('a*?b'); return r.count(a); }",
            "{ Regex r('(a)(a)'); return r.extractGroups(a); }",
            "{ Regex r('(a)'); return r.extractDetailed(a); }",
            "{ RegexExtract r('(a)(?=a*c)', RE_Global); return r.extractGroups(a); }",
            "{ RegexExtract r('(?<x>a)', RE_Global); return r.extractNamedGroups(a); }",
            "{ Regex r('a'); int n = 0; RegexMatchIterator i = r.matchIterator(a); while (i.next()) "
                + "{ ++n; } return n; }",
            "{ Regex r('a(?=a*c)'); int n = 0; RegexMatchIterator i = r.matchIterator(a); while "
                + "(i.next()) { ++n; } return n; }",
            "{ RegexSubst r('a', 'bb', RE_Global); return r.subst(a); }",
            "{ RegexSubst r('a(?=a*c)', 'bb', RE_Global); return r.subst(a); }",
            "{ Regex r(a); return r.match(a); }",
            "{ Scanner s(a); while (!s.atEnd()) { s.advance(); } return s.getColumn(); }",
            "{ Scanner s(a); s.advanceN(SIZE); return s.getBytePos(); }",
            "{ Scanner s(a); int n = 0; for (int i = 0; i < 100; ++i) { s.peekAt(SIZE - 2); } return n; }",
            "{ Scanner s(a); return s.match(b); }",
            "{ Scanner s(a); return s.startsWith(b); }",
            "{ Scanner s(a); return s.extractRange(1, SIZE - 2); }",
            "{ Scanner s(a); for (int i = 0; i < 100; ++i) { s.getColumn(); s.getLine(); } return 1; }",
            "Serializable::serialize(a)",
            "Serializable::serializeToData(a)",
            "Serializable::deserialize(Serializable::serialize(a))",
            "{ Digest d('SHA512'); d.update(a); d.update(b); return d.getDigest(); }",
            "{ TreeMap t(); t.put('a', a); return t.get('a/b/c'); }",
            "{ TreeMap t(); t.put(a, 1); return t.get(a); }",
            "{ GetOpt g({'x': 'x,xx=s@'}); return g.parse(a); }",
            "{ StreamReader r(new StringInputStream(a)); int n = 0; while (exists r.readLine(b)) { ++n; } return n; }",
            "{ StreamReader r(new StringInputStream(a)); int n = 0; while (exists r.readLine('aab')) "
                + "{ ++n; } return n; }",
            "{ StreamReader r(new StringInputStream(a)); return r.readString(-1).size(); }",
            "{ InputStreamLineIterator i(new StringInputStream(a), NOTHING, 'aab'); int n = 0; while "
                + "(i.next()) { ++n; } return n; }",
            "{ EncodingConversionInputStream i(new StringInputStream(a), 'UTF-8', 'UTF-16'); int n = "
                + "0; while (exists i.read(65536)) { ++n; } return n; }",
            "{ BinaryOutputStream o(); TransformOutputStream t(o, get_compressor('bzip2', 9)); "
                + "t.write(a); t.close(); return o.getData().size(); }",
            "{ BinaryOutputStream o(); TransformOutputStream t(o, get_compressor('lz4', 9)); "
                + "t.write(a); t.close(); return o.getData().size(); }",
            "{ BinaryOutputStream o(); TransformOutputStream t(o, get_compressor('zstd', 19)); "
                + "t.write(a); t.close(); return o.getData().size(); }",
            "{ BinaryOutputStream o(); TransformOutputStream t(o, get_compressor('gzip', 9)); "
                + "t.write(a); t.close(); return o.getData().size(); }",
            "{ StringOutputStream o(); StreamWriter w(o); w.printf('%y', a); return o.getData().size(); }",
            "{ StringOutputStream o(); StreamWriter w(o); w.printf('%N', a); return 1; }",
            "{ Queue q(); q.push(a); q.push(b); return q.get() == q.get(); }",
            "{ Channel q(2); q.send(a); q.send(b); return q.recv() == q.recv(); }",
            "{ LazySharedValue v(auto sub () { return a; }); return v.get(); }",
            "{ LazySharedMap v(auto sub (string k) { return a; }); return v.get('a'); }",
            "map $1, new ListIterator(a)",
            "{ ListIterator i(a); i.next(); return i.getValue() == b; }",
            "map $1, new HashIterator(a)",
            "map $1, new HashPairIterator(a)",
            "map $1, new HashListIterator({'a': a})",
            "map $1, new ListHashIterator(a)",
            "map $1, new HashListIterator({'a': a, 'b': b})",
            "map $1, a.iterator()",
            "map $1, a.pairIterator()",
            "map $1, new SingleValueIterator(a)",
            "map $1, new RangeIterator(SIZE)",
            "{ TimeZone t = TimeZone::get(); return t.date(a); }",
            "{ ParseOptions p(0); return p.toStringList(); }",
            "{ Promise p(); p.set(a); return p.getFuture().get() == b; }",
            "{ BufferedStreamReader r(new StringInputStream(a)); int n = 0; while (exists "
                + "r.readLine('aab')) { ++n; } return n; }",
            "{ StringInputStream i(a); int n = 0; while (exists i.read(1)) { ++n; } return n; }",
            "{ StringOutputStream o(); for (int i = 0; i < 1000; ++i) { o.write(<61>); } return o.getData(); }",
            "{ FastCell c(); c.set(a); return c.get() == b; }",
        );

        #! the functions and classes of the binary modules for JSON and YAML
        const DataFormats = (
            "{ JsonSaxParser p(); p.parse(a, sub (auto event) {}); }",
            "{ JsonSaxParser p(); p.parse(make_json(a), sub (auto event) {}); }",
            "{ YamlSaxParser p(); p.parse(a, sub (auto event) {}); }",
            "{ YamlSaxParser p(); p.parse(make_yaml(a), sub (auto event) {}); }",
            "{ YamlDocumentIterator i(a); int n = 0; while (i.next()) { ++n; } return n; }",
            "{ StringOutputStream o(); YamlStreamWriter w(o); w.write(a); w.close(); return 1; }",
            "make_json(a)",
            "make_json(a, JGF_ADD_FORMATTING)",
            "parse_json(make_json(a))",
            "parse_json(a)",
            "parse_json('[' + a + ']')",
            "parse_json(strmul('[', SIZE))",
            "parse_json(strmul('[', 250) + '1' + strmul(']', 250))",
            "parse_json(strmul('{\"a\":', 250) + '1' + strmul('}', 250))",
            "parse_json('\"' + a + '\"')",
            "parse_json('[' + (map $1, xrange(0, SIZE)).join(',') + ']')",
            "parse_json('{' + (map '\"k' + $1 + '\":1', xrange(0, SIZE)).join(',') + '}')",
            "parse_json(strmul(' ', SIZE) + '1')",
            "parse_json('-' + strmul('9', SIZE))",
            "parse_json('1.' + strmul('9', SIZE))",
            "parse_json('\"' + strmul('\\\\u0061', SIZE) + '\"')",
            "make_jsonrpc_request('1.1', 'x', 1, a)",
            "{ JsonSchema s({'type': 'array', 'uniqueItems': True}); s.validate(a); }",
            "{ JsonSchema s({'enum': (b,)}); s.validate(a); }",
            "{ JsonSchema s({'const': b}); s.validate(a); }",
            "{ JsonSchema s({'type': 'array', 'uniqueItems': True}); s.validate((a, b)); }",
            "{ JsonSchema s({'pattern': '^(a+)+$'}); s.validate(a); }",
            "{ StringOutputStream o(); JsonStreamWriter w(o); w.value(a); return 1; }",
            "make_cbor(a)",
            "parse_cbor(make_cbor(a))",
            "make_cbor(number('1e' + SIZE * 10))",
            "make_toon(a)",
            "parse_toon(make_toon(a))",
            "make_yaml(a)",
            "make_yaml(a, BlockStyle)",
            "parse_yaml(make_yaml(a))",
            "parse_yaml(a)",
            "parse_yaml('[' + a + ']')",
            "parse_yaml(strmul('[', SIZE))",
            "parse_yaml(strmul('- ', 250) + '1')",
            "parse_yaml(strmul('[', 250) + '1' + strmul(']', 250))",
            "parse_yaml('[' + (map $1, xrange(0, SIZE)).join(',') + ']')",
            "parse_yaml('{' + (map 'k' + $1 + ': 1', xrange(0, SIZE)).join(',') + '}')",
            "parse_yaml(strmul(' ', SIZE) + '1')",
            "parse_yaml('\"' + a + '\"')",
            "parse_yaml(strmul('9', SIZE))",
            "parse_yaml(strmul('#', SIZE) + '\n1')",
            "parse_yaml(strmul('a\n', SIZE))",
            "parse_yaml(strmul('? ', 1000) + 'a')",
            "parse_yaml(strmul('&a ', 1) + '[1]')",
            "parse_yaml('a: &a [1,1]\nb: &b [*a,*a]\nc: &c [*b,*b]\nd: &d [*c,*c]\ne: &e [*d,*d]\nf: "
                + "&f [*e,*e]\ng: &g [*f,*f]\nh: &h [*g,*g]\ni: &i [*h,*h]\nj: &j [*i,*i]\nk: &k "
                + "[*j,*j]\nl: &l [*k,*k]\nm: &m [*l,*l]\nn: &n [*m,*m]\no: &o [*n,*n]\np: &p [*o,*o]\nq: "
                + "&q [*p,*p]\nr: &r [*q,*q]\ns: &s [*r,*r]\nt: &t [*s,*s]\nu: &u [*t,*t]\nv: &v "
                + "[*u,*u]\nw: &w [*v,*v]\n')",
        );

        #! the classes that sandboxed code can name, and that work on no large value of the caller, only wait, need
        #! access to the host, or are abstract
        const OtherClasses = (
            "Qore::Json::JsonRpcClient",
            "Qore::AbstractBidirectionalIterator", "Qore::AbstractHttpPollConnection",
            "Qore::AbstractIterator", "Qore::AbstractLineIterator", "Qore::AbstractPollOperation",
            "Qore::AbstractPollableIoObject", "Qore::AbstractPollableIoObjectBase",
            "Qore::AbstractQuantifiedBidirectionalIterator", "Qore::AbstractQuantifiedIterator",
            "Qore::AsyncIoController", "Qore::BinaryInputStream", "Qore::Breakpoint", "Qore::CallContext",
            "Qore::DebugProgram", "Qore::DelegatingPollOperation", "Qore::Dir",
            "Qore::EncodingConversionOutputStream", "Qore::EventLoop", "Qore::EventNotifier",
            "Qore::Expression", "Qore::FastResponseSlot", "Qore::File", "Qore::FileInputStream",
            "Qore::FileLineIterator", "Qore::FileOutputStream", "Qore::FilePollOperation", "Qore::FtpClient",
            "Qore::FtpControlPollOperation", "Qore::FtpDataPollOperation", "Qore::FtpPortAcceptPollOperation",
            "Qore::HTTPClient", "Qore::HashKeyIterator", "Qore::HashKeyReverseIterator",
            "Qore::HashListReverseIterator", "Qore::HashPairReverseIterator", "Qore::HashReverseIterator",
            "Qore::HostAttestation", "Qore::HostAttestationSnapshot", "Qore::Http1ClientPollOperationBase",
            "Qore::Http1Connection", "Qore::Http2ClientPollOperationBase", "Qore::Http2PollOperationBase",
            "Qore::Http3ClientPollOperationBase", "Qore::Http3ServerPollOperation",
            "Qore::HttpAcceptPollOperationBase", "Qore::HttpClientConnectionBase",
            "Qore::HttpClientConnectionManagerBase", "Qore::HttpClientPingPollOperationBase",
            "Qore::HttpConnectionLimit", "Qore::HttpConnectionSlot",
            "Qore::HttpFastRoutes", "Qore::HttpIdlePollOperationBase", "Qore::HttpKeepAlivePollOperationBase",
            "Qore::HttpWebSocketPollOperationBase", "Qore::InputStream", "Qore::ListHashReverseIterator",
            "Qore::ListReverseIterator", "Qore::LoggerInterfaceBase", "Qore::ObjectIterator",
            "Qore::ObjectKeyIterator", "Qore::ObjectKeyReverseIterator", "Qore::ObjectPairIterator",
            "Qore::ObjectPairReverseIterator", "Qore::ObjectReverseIterator", "Qore::OutputStream",
            "Qore::PipeInputStream", "Qore::PipeOutputStream", "Qore::PollPipeline", "Qore::Program",
            "Qore::ProgramControl", "Qore::ReadOnlyFile", "Qore::SSLCertificate", "Qore::SSLPrivateKey",
            "Qore::SSLTrustStore", "Qore::SandboxManager", "Qore::SandboxNetworkLease",
            "Qore::SandboxSerializable", "Qore::SendRateMonitor", "Qore::Socket", "Qore::SocketPollOperation",
            "Qore::SocketPollOperationBase", "Qore::StderrOutputStream", "Qore::StdoutOutputStream",
            "Qore::StreamBase", "Qore::StreamPipe", "Qore::TermIOS", "Qore::Transform",
            "Qore::TransformInputStream", "Qore::WebSocketClientPollOperationBase",
            "Qore::WebSocketCloseRecord", "Qore::Thread::AbstractConnectionPool",
            "Qore::Thread::AbstractPoolableResource", "Qore::Thread::AbstractSmartLock",
            "Qore::Thread::AbstractThreadResource", "Qore::Thread::AutoGate", "Qore::Thread::AutoLock",
            "Qore::Thread::AutoReadLock", "Qore::Thread::AutoSemaphore", "Qore::Thread::AutoWriteLock",
            "Qore::Thread::CancellationScope", "Qore::Thread::ChannelIterator", "Qore::Thread::Condition",
            "Qore::Thread::Counter", "Qore::Thread::Future", "Qore::Thread::FutureImpl", "Qore::Thread::Gate",
            "Qore::Thread::Mutex", "Qore::Thread::RWLock", "Qore::Thread::Semaphore", "Qore::Thread::Sequence",
            "Qore::Thread::ThreadCapabilityScope", "Qore::Thread::ThreadPool", "Qore::Thread::WaitGroup",
            "Qore::SQL::AbstractDatasource", "Qore::SQL::AbstractSQLStatement", "Qore::SQL::ColumnarResult",
            "Qore::SQL::Datasource", "Qore::SQL::DatasourceCreatorProof",
            "Qore::SQL::DatasourceCreatorSnapshot", "Qore::SQL::DatasourcePool", "Qore::SQL::SQLStatement",
            "Qore::SQL::SqlMutationDeclaration",
        );

        #! the errors of an expression that does not take the types of the values, or is wrong
        const NotCalled = (
            "PARSE", "RUNTIME-OVERLOAD-ERROR", "RUNTIME-TYPE-ERROR", "METHOD-DOES-NOT-EXIST",
            "OBJECT-METHOD-EVAL-ON-NON-OBJECT", "PSEUDO-METHOD-DOES-NOT-EXIST", "NO-SUCH-FUNCTION",
        );

        #! the pseudo-classes and the values whose methods they have
        const PseudoClasses = {
            "string": StringPseudoClass,
            "binary": BinaryPseudoClass,
            "int": IntPseudoClass,
            "float": FloatPseudoClass,
            "number": NumberPseudoClass,
            "bool": BoolPseudoClass,
            "date": DatePseudoClass,
            "list": ListPseudoClass,
            "hash": HashPseudoClass,
            "any": ValuePseudoClass,
            "code": CallablePseudoClass,
        };
    }

    private {
        #! argument values by kind: each entry has the first, second and third argument of its kind
        hash<string, list<auto>> arguments;

        #! the calls of a test case that went on for too long
        list<string> failures = ();

        #! how many variants were called
        int called = 0;

        #! how many calls stopped at the limit
        int stopped = 0;

        #! the part of the cases that this test runs
        int part;
    }

    #! creates the test for one part of the cases
    /** @param name the name of the test
        @param part the number of the part, from 1 to @ref Parts
    */
    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        if (part < 1 || part > Parts) {
            throw "INVALID-PART", sprintf("there are parts 1 to %d, not %d", Parts, part);
        }
        self.part = part;
        addPartCase(1, "functions", \functionsTest());
        addPartCase(3, "compression is stopped in the operation itself", \compressionTest());
        addPartCase(3, "a split is stopped in the operation itself", \splitTest());
        addPartCase(1, "pseudo-methods", \pseudoMethodsTest());
        addPartCase(1, "operators and statements, rows with an even index", \operatorsTest(), (0,));
        addPartCase(2, "operators and statements, rows with an odd index", \operatorsTest(), (1,));
        addPartCase(3, "a stopped conversion of a binary value to text gives its memory back", \hexArrayTest());
        addPartCase(3, "an operation with a list of indexes is stopped in the operation itself", \indexListTest());
        addPartCase(3, "a search or sort with a comparison of the host stops at the limit", \hostComparisonTest());
        addPartCase(3, "a conversion of a value with many levels stops at the limit", \levelsTest());
        addPartCase(3, "a value with many levels is matched with a type in a short time", \matchTest());
        addPartCase(3, "a value that many elements share is copied once", \sharedElementsTest());
        addPartCase(3, "a conversion of many elements stops at the limit", \convertedElementsTest());
        addPartCase(3, "host code can look at its values after the limit of its sandbox", \hostPartsTest());
        addPartCase(3, "classes", \classesTest());
        addPartCase(2, "JSON and YAML", \dataFormatsTest());
        addPartCase(3, "every class has a row or is named", \classListTest());
        set_return_value(main());
    }

    #! adds a test case if it belongs to the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        string text = strmul("a", Size);
        string near = strmul("a", Size / 2) + "b";
        number digits = number(strmul("7", Size));
        list<auto> shared = sharedList();
        auto shared_hash = sharedHash();
        code yes = auto sub (*auto a, *auto b) { return True; };
        code first = auto sub (*auto a, *auto b) { return a; };
        arguments = {
            "string": ((text, near, text), (near, text, text), (text, "b" + near, "a"), (text, "a", text),
                ("a", text, "x"), ("%y%N%n%s", text, text),
                # a pattern that reads the rest of the text at each of its characters, as an argument of the text
                (text, "a(?=a*c)", "x")),
            "binary": ((binary(text), binary(near), binary("a")), (binary("a"), binary(text), binary(text))),
            "int": ((1 << 40, 1 << 40, 1), (1000000, 3, 9), (3, 1000000, 100), (0, 0, 0), (-1, -1, -1)),
            "float": ((1e300, 1e300), (1.5, 3.0)),
            "number": ((digits, digits), (digits, 3n)),
            "bool": ((True,), (False,)),
            "date": ((2026-12-28, 2020-01-01), (1000000D, 2026-12-28)),
            "list": ((shared, shared), ((map $1, xrange(0, Size)), (map Size - $1, xrange(0, Size))),
                ((text, text), (text + "b", text)), ((map digits, xrange(0, 1000)), (map text, xrange(0, 10000)))),
            "hash": ((shared_hash, shared_hash), ({"a": text}, {"a": text + "b"})),
            "code": ((yes,), (first,)),
            "any": ((shared, shared), (shared_hash, shared_hash), (text, text + "b"), (digits, digits),
                ((map digits, xrange(0, 1000)), (map text, xrange(0, 10000)))),
        };
    }

    functionsTest() {
        called = stopped = 0;
        failures = ();
        callFunctions(Namespace::forName("::"));
        # hundreds of variants can be called in a sandbox, and many of them have work for longer than the limit
        assertEq((), failures);
        assertGt(400, called);
        assertGt(20, stopped);
    }

    #! The texts of the other cases are compressed before the limit is reached
    compressionTest() {
        hash<auto> compression = {
            "bzip2": "bzip2",
            "compress": "zlib",
            "gzip": "zlib",
            "deflate_raw": "raw deflate",
            "brotli": "Brotli",
            "zstd": "Zstd",
        };
        # 16 MB that no algorithm takes in one step; the host makes them
        string repeated = strmul(get_random_bytes(3000).toBase64(), 4000);
        # Zstd takes a text that repeats itself in little more time than the limit: this one has no repetitions
        string random = get_random_bytes(12000000).toBase64();
        foreach hash<auto> i in (compression.pairIterator()) {
            string text = i.key == "zstd" ? random : repeated;
            foreach auto data in ((text, binary(text))) {
                SandboxManager sm();
                sm.setCPUTimeLimit(1);
                Program p(SandboxPo);
                p.setSandboxManager(sm);
                p.parse(sprintf("auto sub run(auto data) { return %s(data).size(); }", i.key), "compression");
                string err;
                try {
                    p.callFunction("run", data);
                } catch (hash<ExceptionInfo> ex) {
                    err = ex.err + " " + ex.desc;
                }
                # the operation that asked is the compression, not the code after it
                assertRegex("^SANDBOX-TIMEOUT compressing " + i.value + " data: ", err ?? "not stopped",
                    i.key + " " + data.type());
            }
        }
    }

    #! The other cases have texts that are split in less time than the limit
    splitTest() {
        # the host makes the texts
        string text = strmul("a,", 2000000);
        list<string> others = ();
        foreach hash<auto> i in ({
            "return split(\",\", a).size();": text,
            "return a.split(\",\").size();": text,
            "return split(binary(\",\"), a).size();": binary(text),
            "return a.split(binary(\",\")).size();": binary(text),
            "return split(\",\", a, \"'\").size();": text,
            "return a.split(\",\", \"'\").size();": text,
            # one field with many quotes that an escape precedes
            "return a.split(\",\", \"'\")[0].size();": "'" + strmul("\\'", 2000000) + "'",
            # an encoding with states is split in UTF-8
            "return split(a[0], a[1]).size();": (convert_encoding(",", "ISO-2022-JP"),
                convert_encoding(text, "ISO-2022-JP")),
        }.pairIterator()) {
            SandboxManager sm();
            sm.setCPUTimeLimit(1);
            Program p(SandboxPo);
            p.setSandboxManager(sm);
            p.parse("auto sub run(auto a) { " + i.key + " }", "split");
            string err;
            try {
                p.callFunction("run", i.value);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err + " " + ex.desc;
            }
            if (err !~ /^SANDBOX-TIMEOUT split: /) {
                others += i.key + ": " + (err ?? "not stopped");
            }
        }
        assertEq((), others);
    }

    #! What was already written is released when the limit stops the operation
    hexArrayTest() {
        binary b = binary(strmul("x", 20000000));
        SandboxManager sm();
        sm.setCPUTimeLimit(10);
        # with this limit the memory is counted
        sm.setMemoryLimit(4000000000);
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(sm);
        p.parse("int sub t(binary b) { return b.toHexArray('0x', ', ').size(); }", "hex-array");
        int before = sm.getMemoryUsage();
        for (int i = 0; i < 3; ++i) {
            assertThrows("SANDBOX-TIMEOUT", "binary hex array", \p.callFunction(), ("t", b));
            assertEq(before, sm.getMemoryUsage(), "call " + (i + 1));
        }
    }

    #! In the other cases, the limit can be reached while the list of indexes is made
    indexListTest() {
        # the host makes the values; characters of two bytes, as the search for one starts at the beginning
        string text = strmul("\u00e4", Size);
        list<int> indexes = map $1 * 2, xrange(0, Size / 2);
        foreach hash<auto> i in ({
            "auto c = a; return (remove c[x]).length();": "remove operator",
            "auto c = a; delete c[x]; return c.length();": "remove operator",
            "return a[x].length();": "list of string indexes",
            # a range in a list of selectors has a loop of its own in compiled code, and as the source of a map
            "return a[x[0], x[1]..x[x.size() - 1]].length();": "list of string indexes",
            "auto r = map $1, a[x[0], x[1]..x[x.size() - 1]]; return r.length();": "list of string indexes",
        }.pairIterator()) {
            SandboxManager sm();
            sm.setCPUTimeLimit(50);
            Program p(SandboxPo);
            p.setSandboxManager(sm);
            p.parse("auto sub run(auto a, auto x) { " + i.key + " }", "indexes");
            string err;
            try {
                p.callFunction("run", text, indexes);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err + " " + ex.desc;
            }
            assertRegex("^SANDBOX-TIMEOUT " + i.value + ": ", err, i.key);
            # with few of them, the result is as before
            assertEq(i.key =~ /return c/ ? Size - 2 : 2, p.callFunction("run", text, (0, 5)), i.key);
        }
    }

    #! The comparison is code of the host, which does not check the limit: the operation does after each call
    hostComparisonTest() {
        list<auto> values = map $1, xrange(1, 300000);
        foreach hash<auto> i in ({
            "min": 1, "max": 3, "sort": (1, 2, 3), "sort_stable": (1, 2, 3), "sort_descending": (3, 2, 1),
            "sort_descending_stable": (3, 2, 1),
        }.pairIterator()) {
            int calls = 0;
            # without a loop or a call, so that nothing in it looks at the limit
            code<int(auto, auto)> compare = int sub (auto a, auto b) {
                ++calls;
                return a <=> b;
            };
            string source = "auto sub run(auto a, code f) { return " + i.key + "(a, f); }";
            SandboxManager sm();
            sm.setCPUTimeLimit(CpuMs);
            Program p(SandboxPo);
            p.setSandboxManager(sm);
            p.parse(source, "comparison");
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("run", values, compare));
            assertGt(0, calls, i.key);
            assertLt(values.size() - 1, calls, i.key + " is stopped before the end");
            # within the limit the result is as without one
            SandboxManager sm2();
            sm2.setCPUTimeLimit(60000);
            Program p2(SandboxPo);
            p2.setSandboxManager(sm2);
            p2.parse(source, "comparison");
            assertEq(i.value, p2.callFunction("run", (2, 1, 3), compare), i.key);
        }
    }

    #! The type has as many levels as the value, so each path to a container leads to a conversion of its own
    levelsTest() {
        string lists = strmul("list<", TypeLevels + 1) + "LEAF" + strmul(">", TypeLevels + 1);
        string hashes = strmul("hash<string, ", TypeLevels) + "LEAF" + strmul(">", TypeLevels);
        foreach hash<auto> i in ({
            "a list with another leaf type": (lists, "softstring", sharedList(TypeLevels)),
            "a list with a narrower leaf type": (lists, "int", sharedAutoList(TypeLevels)),
            "a hash with another leaf type": (hashes, "softstring", sharedHash(TypeLevels)),
            "a hash with a narrower leaf type": (hashes, "int", sharedHash(TypeLevels)),
        }.pairIterator()) {
            string type = replace(i.value[0], "LEAF", i.value[1]);
            foreach string body in (("return cast<TYPE>(a);", "TYPE x = a; return x;", "return f(a);")) {
                SandboxManager sm();
                sm.setCPUTimeLimit(100);
                Program p(SandboxPo);
                p.setSandboxManager(sm);
                p.parse(replace("auto sub f(TYPE x) { return x; }\nauto sub run(auto a) { " + body + " }",
                    "TYPE", type), "levels");
                int start = get_thread_cpu_time_ns();
                assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("run", i.value[2]), i.key + ": " + body);
                assertLt(5000, (get_thread_cpu_time_ns() - start) / 1000000, i.key + ": " + body);
            }
        }
    }

    #! A type that is only tested has no limit, so each container is tested once with each type
    /** With many levels no variant is called that converts the value, as that takes a time of the size of all paths
    */
    matchTest() {
        string sandbox_code = "
auto sub f(LISTS<int> x) { return 'list int'; }
auto sub f(LISTS<string> x) { return 'list string'; }
auto sub f(HASHES<int> x) { return 'hash int'; }
auto sub f(HASHES<string> x) { return 'hash string'; }
auto sub f(auto x) { return 'any'; }
auto sub types(auto a) {
    return (a instanceof LISTS<int>, a instanceof LISTS<string>, a instanceof HASHES<int>,
        a instanceof HASHES<string>, a instanceof softlist<LISTS1<int>>, a instanceof softlist<LISTS1<string>>);
}
";
        # the number of levels does not change the result
        hash<auto> small_types = {};
        foreach hash<auto> i in ({"with shared levels": MatchLevels, "small": 5, "at the limit": 9}.pairIterator()) {
            int levels = i.value;
            # the last level is that of the type that is named
            string code_text = sandbox_code;
            foreach string type in (("int", "string")) {
                code_text = replace(code_text, "LISTS1<" + type + ">",
                    strmul("list<", levels) + type + strmul(">", levels));
                code_text = replace(code_text, "LISTS<" + type + ">",
                    strmul("list<", levels + 1) + type + strmul(">", levels + 1));
                code_text = replace(code_text, "HASHES<" + type + ">",
                    strmul("hash<string, ", levels) + type + strmul(">", levels));
            }
            Program p(PO_NEW_STYLE);
            p.parse(code_text, "match");
            foreach hash<auto> row in ({
                "list int": sharedAutoList(levels), "list string": sharedAutoList(levels, "a"),
                "hash int": sharedHash(levels), "hash string": sharedHash(levels, "a"),
            }.pairIterator()) {
                string label = i.key + ": " + row.key;
                bool is_list = row.key =~ /list/;
                int start = get_thread_cpu_time_ns();
                list<auto> types = p.callFunction("types", row.value);
                assertLt(500, (get_thread_cpu_time_ns() - start) / 1000000, label);
                # another value in the last of all places: all others are tested before it is found
                auto near = is_list ? sharedAutoList(levels - 1, 1.5) : sharedHash(levels - 1, 1.5);
                auto other;
                if (is_list) {
                    list<auto!> l = (row.value[0], near);
                    other = l;
                } else {
                    hash<auto!> h = {};
                    h.a = row.value.a;
                    h.b = near;
                    other = h;
                }
                start = get_thread_cpu_time_ns();
                assertEq("any", p.callFunction("f", other), label);
                assertEq((False, False, False, False, False, False), p.callFunction("types", other), label);
                assertLt(500, (get_thread_cpu_time_ns() - start) / 1000000, label);
                # without sharing, for the values that are small enough
                if (levels < 10) {
                    auto full = is_list ? sharedAutoList(levels, row.key =~ /int/ ? 1 : "a", False)
                        : sharedHash(levels, row.key =~ /int/ ? 1 : "a", False);
                    assertEq(p.callFunction("types", full), types, label);
                    assertEq(row.key, p.callFunction("f", full), label);
                    assertEq(row.key, p.callFunction("f", row.value), label);
                }
                assertEq(small_types{row.key} ?? types, types, label);
                small_types{row.key} = types;
            }
        }
    }

    #! A copy without types: it takes no longer than the size of the value allows, and its result is the same
    sharedElementsTest() {
        # more elements in all paths than are copied before the copies are remembered
        auto inner = auto_cast(sharedList(17));
        auto small = auto_cast(map $1, xrange(0, 1000));
        list<string> slow = ();
        foreach hash<auto> i in ({
            "list": (auto_cast(map inner, xrange(0, 1000)), auto_cast(map small, xrange(0, 300))),
            "hash": (auto_cast(map {"k" + $1: inner}, xrange(0, 1000)),
                auto_cast(map {"k" + $1: small}, xrange(0, 300))),
        }.pairIterator()) {
            foreach string body in (i.key == "list"
                ? ("list l = a; push l, 'x'; pop l; return l;", "return cast<list>(a);", "return ('x',) + a;",
                    "list l = ('x',); l += a; shift l; return l;",
                    "list l = ('x', 'y'); splice l, 1, 1, a; shift l; return l;",
                    "list l = ('x', 'y'); extract l, 1, 1, a; shift l; return l;",
                    "list<list> l = a; return l;", "return cast<list<list>>(a);", "return typed_list(a);",
                    "list<*softlist> l = a; return l;")
                : ("hash h = a; h.x = 1; remove h.x; return h;", "return cast<hash>(a);", "return {'x': 'x'} + a;",
                    "hash h = {'x': 1}; h += a; remove h.x; return h;",
                    "hash<string, list> h = a; return h;", "return cast<hash<string, list>>(a);",
                    "return typed_hash(a);", "hash<string, *list> h = a; return h;",
                    "hash h = {'x': 1}; h += o; remove h.x; return h;", "return {'x': 'x'} + o;",
                    "hash h = {'x': 1}; o.addTo(\\h); remove h.x; return h;",
                    "hash h = {'x': 1}; o.addSubclassTo(\\h); remove h.x; return h;")) {
                Program p(PO_NEW_STYLE);
                # an object whose members keep the types of their values
                p.parse("class O {\n    public {" + (foldl $1 + $2, (map sprintf(" auto k%d;", $1), xrange(0, 1000)))
                    + " }\n    constructor(auto a) { if (a.typeCode() == NT_HASH) { map self{$1.key} = $1.value, "
                    "a.pairIterator(); } }\n    addTo(reference<hash> h) { h += self; }\n"
                    "    addSubclassTo(reference<hash> h) { h += new S(self); }\n}\n"
                    "class S inherits O { constructor(O o) : O({}) { map self{$1} = o{$1}, keys o; } }\n"
                    "our O o;\nsub make(auto a) { o = new O(a); }\n"
                    "list<auto> sub typed_list(list<list> l) { return l; }\n"
                    "hash<auto> sub typed_hash(hash<string, list> h) { return h; }\n"
                    "auto sub run(auto a) { " + body + " }", "elements");
                p.callFunction("make", i.value[0]);
                int start = get_thread_cpu_time_ns();
                auto result = p.callFunction("run", i.value[0]);
                # all of them are measured, so that one that is slow does not hide the others
                int ms = (get_thread_cpu_time_ns() - start) / 1000000;
                if (ms >= 5000) {
                    slow += sprintf("%s: %s", i.key, body);
                }
                assertEq(i.value[0].size() + (body =~ /'x'\S* \+/ ? 1 : 0), result.size(), i.key + ": " + body);
                # the values are the same as before
                p.callFunction("make", i.value[1]);
                result = p.callFunction("run", i.value[1]);
                if (body =~ /\bo\b/) {
                    # the members that the object declares and that this value does not have
                    result = map {$1.key: $1.value}, result.pairIterator(), exists $1.value;
                }
                if (body =~ /'x'\S* \+/) {
                    i.key == "list" ? shift result : remove result.x;
                }
                assertTrue(i.value[1] == result, i.key + ": " + body);
            }
        }
        assertEq((), slow);
    }

    #! Each element is a value of its own: the conversion asks for the limit, not the code after it
    convertedElementsTest() {
        auto lists = auto_cast(map (map $1, xrange(0, 3)), xrange(0, 100000));
        auto hashes = auto_cast(map {"k" + $#: $1}, lists);
        # an object whose members keep the types of their values
        Program host(PO_NEW_STYLE);
        host.parse("class O { public {" + (foldl $1 + $2, (map sprintf(" auto k%d;", $1), xrange(0, 1000)))
            + " } constructor(hash<auto> h) { map self{$1.key} = $1.value, h.pairIterator(); } }\n"
            "auto sub make(hash<auto> h) { return new O(h); }", "members");
        object members = host.callFunction("make",
            map {"k" + $1: (map (map $1, xrange(0, 3)), xrange(0, 1000))}, xrange(0, 1000));
        foreach hash<auto> i in ((
            {"op": "type conversion", "value": lists, "code": "list<list> l = a; return l.size();"},
            {"op": "type conversion", "value": lists, "code": "return cast<list<list>>(a).size();"},
            {"op": "type conversion", "value": hashes, "code": "hash<string, list> h = a; return h.size();"},
            {"op": "type conversion", "value": hashes, "code": "return cast<hash<string, list>>(a).size();"},
            {"op": "(hash|object) merge", "value": members,
                "code": "hash h = {}; h += a; return h.size();"},
            {"op": "(hash|object) merge", "value": members,
                "code": "return ({'a': 1} + a).size();"},
        )) {
            SandboxManager sm();
            sm.setCPUTimeLimit(2);
            Program p(SandboxPo);
            p.setSandboxManager(sm);
            p.parse("auto sub run(auto a) { " + i.code + " }", "converted");
            string err = "not stopped";
            try {
                p.callFunction("run", i.value);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err + " " + ex.desc;
            }
            assertRegex("^SANDBOX-TIMEOUT .*" + i.op, err, i.code);
            # the same with a limit that is not reached
            sm.setCPUTimeLimit(60000);
            assertGt(999, p.callFunction("run", i.value), i.code);
        }
    }

    #! The parts that host code has after a limit are counted only then, and anew for each call
    hostPartsTest() {
        list<auto> values = map ("a": $1, "b": ($1,)), xrange(0, 1000);
        list<auto> same = map ("a": $1, "b": ($1,)), xrange(0, 1000);
        string text = strmul("a", Size);
        # each part alone: one that is stopped doesn't hide the others
        hash<string, code<bool()>> parts = {
            "a comparison": bool sub () { return values == same; },
            "a range of a string from its end": bool sub () { return text[-1, -2, -3] == "aaa"; },
            "a compression": bool sub () { return compress(text).size() > 0; },
        };
        string part;
        hash<auto> done = {};
        # host code that a sandbox calls: it is stopped, and looks at its values then
        code<auto()> endless = auto sub () {
            on_exit {
                done{part} = parts{part}();
            }
            list<auto> shared = sharedList(Levels);
            return shared == sharedList(Levels);
        };
        SandboxManager sm();
        sm.setCPUTimeLimit(100);
        Program sandbox(PO_NEW_STYLE);
        sandbox.setSandboxManager(sm);
        sandbox.parse("auto sub run(code f) { return f(); }", "host-parts");
        # the interrupt of another sandbox is no limit of this thread
        SandboxManager other();
        other.requestInterrupt();
        on_exit {
            other.clearInterrupt();
        }
        for (int i = 0; i < 150; ++i) {
            if (values != same) {
                fail("the values are the same");
            }
        }
        # more than once: a call leaves nothing for the next one
        hash<auto> results = {};
        for (int i = 0; i < 3; ++i) {
            done = {};
            foreach part in (keys parts) {
                assertThrows("SANDBOX-TIMEOUT", \sandbox.callFunction(), ("run", endless));
            }
            results{"call " + i} = done;
        }
        # all results at once, so that one that is missing doesn't hide the others
        hash<auto> expected = map {$1: True}, keys parts;
        assertEq({"call 0": expected, "call 1": expected, "call 2": expected}, results);
    }

    pseudoMethodsTest() {
        called = stopped = 0;
        failures = ();
        foreach hash<auto> i in (PseudoClasses.pairIterator()) {
            foreach AbstractMethod m in (i.value.getMethods()) {
                foreach AbstractVariant v in (m.getVariants()) {
                    callVariant(sprintf("<%s>::%s(%s)", i.key, m.getName(), v.getParamString()),
                        "a0." + m.getName() + "(ARGS)", v, i.key);
                }
            }
        }
        assertEq((), failures);
        assertGt(100, called);
        assertGt(5, stopped);
    }

    #! Every second row, so that the parts take a similar time, also with new rows
    operatorsTest(int first) {
        list<string> rows = map $1, Operators, $# % 2 == first;
        assertEq((Operators.size() + 1 - first) / 2, rows.size());
        expressions(rows);
    }

    classesTest() {
        expressions(ClassUses);
    }

    dataFormatsTest() {
        expressions(DataFormats);
    }

    #! A new class that sandboxed code can use needs a row, or a decision that it needs none
    classListTest() {
        string rows = (Operators + ClassUses + DataFormats).join("\n");
        list<string> missing = ();
        list<string> found = ();
        code walk = sub (Namespace ns) {
            foreach Class c in (ns.getClasses()) {
                string path = c.getPathName();
                # the classes of reflection describe the Program, and those for debugging are not in a release build
                if (!c.isBuiltin() || path =~ /^Qore::(Reflection::|Dbg|DebugProgram)/ || !mayName(path)) {
                    continue;
                }
                found += path;
                if (!inlist(path, OtherClasses) && !rows.regex("\\b" + c.getName() + "\\b")) {
                    missing += path;
                }
            }
        };
        list<Namespace> todo = (Namespace::forName("::"),);
        while (todo) {
            Namespace ns = shift todo;
            walk(ns);
            todo += (select ns.getNamespaces(), $1.isBuiltin());
        }
        assertEq((), missing);
        assertGt(100, found.size());
    }

    #! Returns True if sandboxed code may name the class
    private bool mayName(string path) {
        try {
            Program p(SandboxPo);
            p.parse(sprintf("auto sub t(*%s x) { return x; }", path), "t");
            return True;
        } catch () {
            return False;
        }
    }

    private static list<auto> sharedList(int levels = Levels) {
        list<auto> l = (1, 2);
        for (int i = 0; i < levels; ++i) {
            l = (l, l);
        }
        return l;
    }

    #! With \a shared each level has the same value twice, else two values that are equal
    private static auto sharedHash(int levels = Levels, auto first = 1, bool shared = True) {
        if (!levels) {
            return first;
        }
        hash<auto!> x = {};
        x.a = sharedHash(levels - 1, first, shared);
        x.b = shared ? x.a : sharedHash(levels - 1, first, shared);
        return x;
    }

    #! Lists without an element type
    private static list<auto!> sharedAutoList(int levels, auto first = 1, bool shared = True) {
        list<auto!> l = ();
        if (!levels) {
            l = (first, first);
            return l;
        }
        push l, sharedAutoList(levels - 1, first, shared);
        push l, shared ? l[0] : sharedAutoList(levels - 1, first, shared);
        return l;
    }

    #! Evaluates each expression, or runs each block, with each pair of values
    private expressions(list<string> rows) {
        failures = ();
        foreach string row in (rows) {
            string body = row =~ /^\{ / ? row : "{ return " + row + "; }";
            # at least one pair of values must be of a type that the expression takes
            hash<string, string> refused = {};
            bool worked = False;
            foreach hash<auto> i in (Values.pairIterator()) {
                string source = ValueCode + sprintf("auto sub va() { return %s; }\nauto sub vb() { return %s; }\n",
                    i.value[0], i.value[1]) + "auto sub t(auto a, auto b) " + body;
                source = replace(replace(source, "LEVELS", Levels.toString()), "SIZE", Size.toString());
                string err = check(sprintf("%s with %s", row, i.key), source, list<auto> sub (Program p) {
                    return (p.callFunction("va"), p.callFunction("vb"));
                });
                if (inlist(err, NotCalled)) {
                    refused{i.key} = err;
                } else {
                    worked = True;
                }
            }
            assertTrue(worked, sprintf("%s: %y", row, refused));
        }
        assertEq((), failures);
    }

    private callFunctions(Namespace ns) {
        foreach Function f in (ns.getFunctions()) {
            # the functions of a debug build for tests of Qore itself can end the process
            if (!f.isBuiltin() || f.getName() =~ /^(dbg_|qore_test_)/) {
                continue;
            }
            string path = ns.isRoot() ? f.getName() : ns.getPathName() + "::" + f.getName();
            foreach AbstractVariant v in (f.getVariants()) {
                callVariant(sprintf("%s(%s)", path, v.getParamString()), path + "(ARGS)", v);
            }
        }
        map callFunctions($1), ns.getNamespaces(), $1.isBuiltin();
    }

    #! Calls a variant with all of its arguments, and once more without those that have a default value
    private callVariant(string label, string call, AbstractVariant v, *string self_kind) {
        list<string> types = map $1.getName(), v.getParamTypes();
        string params = v.getParamString();
        callWith(label, call, types, self_kind, params =~ /\.\.\./);
        int needed = types.size();
        int defaults = params.split(" = ").size() - 1;
        while (needed && (defaults-- > 0 || types[needed - 1] =~ /^\*/)) {
            --needed;
        }
        if (needed < types.size()) {
            callWith(label, call, needed ? types[0..(needed - 1)] : (), self_kind, False);
        }
    }

    private callWith(string label, string call, list<string> types, *string self_kind, bool more) {
        list<string> kinds = self_kind ? (self_kind,) : ();
        foreach string type in (types) {
            *string kind = kindOf(type);
            if (!kind) {
                # the arguments up to an optional one of another type are enough; no call without a required one
                if (type =~ /^\*/) {
                    break;
                }
                return;
            }
            kinds += kind;
        }
        if (more) {
            kinds += ("any", "any");
        }
        list<string> names = map "a" + $#, kinds;
        string args = (self_kind ? extract_rest(names) : names).join(", ");
        string source = sprintf("auto sub t(%s) { return %s; }", (map "auto " + $1, names).join(", "),
            replace(call, "ARGS", args));
        int rows = 1;
        map rows = max(rows, arguments{$1}.size()), kinds;
        for (int row = 0; row < rows; ++row) {
            hash<string, int> seen = {};
            list<auto> values = ();
            foreach string kind in (kinds) {
                list<auto> of_kind = arguments{kind}[row % arguments{kind}.size()];
                int pos = seen{kind} ?? 0;
                push values, of_kind[pos % of_kind.size()];
                seen{kind} = pos + 1;
            }
            string err = check(sprintf("%s, values %d", label, row), source, list<auto> sub (Program p) {
                return values;
            });
            if (err == "PARSE") {
                # sandboxed code may not call it
                return;
            }
            if (err == "SANDBOX-TIMEOUT") {
                ++stopped;
            }
        }
        ++called;
    }

    private static list<string> extract_rest(list<string> names) {
        shift names;
        return names;
    }

    private static *string kindOf(string type) {
        type =~ s/^\*//;
        if (type =~ /^reference/) {
            return NOTHING;
        }
        if (type =~ /^(auto|any)|\|/) {
            return "any";
        }
        if (type == "data") {
            return "string";
        }
        if (type =~ /^(soft)?timeout$/) {
            return "int";
        }
        return (type =~ x/^(?:soft)?(string|binary|int|float|number|bool|date|list|hash|code)\b/)[0];
    }

    #! Calls the function t() of the source in a sandbox and checks its CPU time
    /** @return "ok", the error of the call, or "PARSE" if sandboxed code may not have the source
    */
    private string check(string label, string source, code<list<auto>(Program)> get_values) {
        string err;
        int ms;
        for (int i = 0; i < Tries; ++i) {
            Program p(SandboxPo);
            p.loadModule("json");
            p.loadModule("yaml");
            SandboxManager sm();
            sm.setFilesystemDefaultPolicy(False);
            sm.setNetworkDefaultPolicy(False);
            p.setSandboxManager(sm);
            try {
                p.parse(source, "t");
            } catch () {
                return "PARSE";
            }
            list<auto> values = get_values(p);
            sm.setMemoryLimit(MemoryBytes);
            sm.setCPUTimeLimit(CpuMs);
            err = "ok";
            int start = get_thread_cpu_time_ns();
            try {
                p.callFunctionArgs("t", values);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
            }
            ms = (get_thread_cpu_time_ns() - start) / 1000000;
            if (ms <= (err == "SANDBOX-TIMEOUT" ? StopMs : LightMs)) {
                return err;
            }
        }
        failures += sprintf("%s: %d ms of CPU time with a limit of %d ms: %s", label, ms, CpuMs, err);
        return err;
    }
}
