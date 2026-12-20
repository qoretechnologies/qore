/*
    QoreNet.cpp

    Network functions

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include "qore/Qore.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreNetInternal.h"

#include <cstdlib>
#include <cstring>
#include <strings.h>

#define QORE_NET_ADDR_BUF_LEN 80

QoreListNode* qore_socket_resolve_addrinfo_asyncio(ExceptionSink* xsink, const char* node,
    const char* service, int family, int flags, int socktype, int protocol, int timeout_ms);
QoreHashNode* qore_socket_resolve_hostbyaddr_asyncio(ExceptionSink* xsink, const struct sockaddr_storage& addr,
    socklen_t len, int timeout_ms);

int q_get_af(int type) {
   if (type >= 0)
      return type;

   switch (type) {
      case Q_AF_UNSPEC:
         return AF_UNSPEC;
      case Q_AF_INET6:
         return AF_INET6;
   }

   return AF_INET;
}

int q_get_raf(int type) {
   if (type < 0)
      return type;

   switch (type) {
      case AF_UNSPEC:
         return Q_AF_UNSPEC;
      case AF_INET6:
         return Q_AF_INET6;
   }

   return Q_AF_INET;
}

int q_get_sock_type(int t) {
   if (t >= 0)
      return t;

   return SOCK_STREAM;
}

int q_addr_to_string(int family, const char* addr, QoreString& str) {
   family = q_get_af(family);

   char buf[QORE_NET_ADDR_BUF_LEN];
   if (!inet_ntop(family, addr, buf, QORE_NET_ADDR_BUF_LEN))
      return -1;
   str.concat(buf);
   return 0;
}

QoreStringNode* q_addr_to_string(int family, const char* addr) {
   family = q_get_af(family);

   char buf[QORE_NET_ADDR_BUF_LEN];
   return inet_ntop(family, addr, buf, QORE_NET_ADDR_BUF_LEN) ? new QoreStringNode(buf) : 0;
}

int q_addr_to_string2(const struct sockaddr* ai_addr, QoreString& str) {
   size_t slen = str.strlen();

   const void* addr;
   if (ai_addr->sa_family == AF_INET) {
      struct sockaddr_in* ipv4 = (struct sockaddr_in*)ai_addr;
      addr = &(ipv4->sin_addr);
      str.reserve(slen + INET_ADDRSTRLEN + 1);
   } else if (ai_addr->sa_family == AF_INET6) {
      struct sockaddr_in6* ipv6 = (struct sockaddr_in6*)ai_addr;
      addr = &(ipv6->sin6_addr);
      str.reserve(slen + INET6_ADDRSTRLEN + 1);
   }
#ifdef HAVE_SYS_UN_H
   // windows does not support UNIX sockets, for example
   else if (ai_addr->sa_family == AF_UNIX) {
      struct sockaddr_un* un = (struct sockaddr_un*)ai_addr;
      str.concat(un->sun_path);
      return 0;
   }
#endif
   else
      return -1;

   if (!inet_ntop(ai_addr->sa_family, addr, (char*)(str.getBuffer() + slen), str.capacity() - slen))
      return -1;

   str.terminate(slen + strlen(str.getBuffer() + slen));
   return 0;
}


QoreStringNode* q_addr_to_string2(const struct sockaddr* ai_addr) {
   SimpleRefHolder<QoreStringNode> str(new QoreStringNode);

   return q_addr_to_string2(ai_addr, **str) ? 0 : str.release();
}

int q_get_port_from_addr(const struct sockaddr* ai_addr) {
   if (ai_addr->sa_family == AF_INET) {
      const struct sockaddr_in* ipv4 = (struct sockaddr_in*)ai_addr;
      return ntohs(ipv4->sin_port);
   } else if (ai_addr->sa_family == AF_INET6) {
      const struct sockaddr_in6* ipv6 = (struct sockaddr_in6*)ai_addr;
      return ntohs(ipv6->sin6_port);
   }

   return -1;
}

static const QoreHashNode* q_net_get_hash(const QoreValue& v);
static QoreStringNode* q_net_get_hash_string_value(const QoreHashNode& h, const char* key);
static int q_net_get_hash_int_value(const QoreHashNode& h, const char* key, int def);

//! Get host's IP address (struct in_addr*) from name.
int q_gethostbyname(const char* host, struct in_addr* sin_addr) {
   QORE_TRACE("q_gethostbyname()");

   ExceptionSink xsink;
    ReferenceHolder<QoreListNode> addrs(
        qore_socket_resolve_addrinfo_asyncio(&xsink, host, nullptr, AF_INET, 0, SOCK_STREAM, 0, -1), &xsink);
    if (xsink || !addrs || addrs->empty()) {
        xsink.clear();
        return -1;
    }

    ConstListIterator li(*addrs);
    while (li.next()) {
        const QoreHashNode* h = q_net_get_hash(li.getValue());
        if (!h || q_net_get_hash_int_value(*h, "family", AF_UNSPEC) != AF_INET) {
            continue;
        }
        SimpleRefHolder<QoreStringNode> address(q_net_get_hash_string_value(*h, "address"));
        if (address && inet_pton(AF_INET, address->c_str(), sin_addr) == 1) {
            return 0;
        }
    }

    return -1;
}

// Used by QoreSocket.cpp via the extern declaration in QoreNet.h.  Cannot be
// static — non-SCU builds compile QoreSocket.cpp and QoreNet.cpp as separate TUs.
const char* q_af_to_str(int af) {
   switch (af) {
      case AF_INET:
         return "ipv4";
      case AF_INET6:
         return "ipv6";
      case AF_UNIX:
         return "unix";
#ifdef AF_PACKET
      case AF_PACKET:
         return "mac";
#endif
#ifdef AF_LINK
      case AF_LINK:
         return "mac";
#endif
   }
   return "unknown";
}

void q_af_to_hash(int af, QoreHashNode& h, ExceptionSink* xsink) {
    h.setKeyValue("type", af, xsink);
    h.setKeyValue("typename", new QoreStringNode(q_af_to_str(af)), xsink);
}

static const QoreHashNode* q_net_get_hash(const QoreValue& v) {
    return v.getType() == NT_HASH ? v.get<const QoreHashNode>() : nullptr;
}

// note: the value can be held in inline short string storage, which has no QoreStringNode, so the
// node value helper is used to materialize such values; the caller owns the returned reference
static QoreStringNode* q_net_get_hash_string_value(const QoreHashNode& h, const char* key) {
    QoreValue v = h.getKeyValue(key);
    if (v.getType() != NT_STRING) {
        return nullptr;
    }
    return QoreStringNodeValueHelper(v).getReferencedValue();
}

static int q_net_get_hash_int_value(const QoreHashNode& h, const char* key, int def = 0) {
    QoreValue v = h.getKeyValue(key);
    return v.isNullOrNothing() ? def : static_cast<int>(v.getAsBigInt());
}

static void q_net_set_host_family(QoreHashNode& h, int family, int len) {
    qore_hash_private* hh = qore_hash_private::get(h);
    switch (family) {
        case AF_INET:
            hh->setKeyValueIntern("typename", new QoreStringNode("ipv4"));
            hh->setKeyValueIntern("type", AF_INET);
            hh->setKeyValueIntern("len", len ? len : 4);
            break;
        case AF_INET6:
            hh->setKeyValueIntern("typename", new QoreStringNode("ipv6"));
            hh->setKeyValueIntern("type", AF_INET6);
            hh->setKeyValueIntern("len", len ? len : 16);
            break;
        default:
            hh->setKeyValueIntern("typename", new QoreStringNode("unknown"));
            break;
    }
}

static QoreHashNode* q_net_addrinfo_list_to_host_hash(const char* host, QoreListNode& addrs) {
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), &xsink);
    ReferenceHolder<QoreListNode> addresses(new QoreListNode(stringTypeInfo), &xsink);
    if (xsink || !result || !addresses) {
        xsink.clear();
        return nullptr;
    }

    const QoreHashNode* first = nullptr;
    int first_family = AF_UNSPEC;
    ConstListIterator li(addrs);
    while (li.next()) {
        const QoreHashNode* h = q_net_get_hash(li.getValue());
        if (!h) {
            continue;
        }
        if (!first) {
            first = h;
            first_family = q_net_get_hash_int_value(*h, "family", AF_UNSPEC);
        }
        if (q_net_get_hash_int_value(*h, "family", AF_UNSPEC) == first_family) {
            SimpleRefHolder<QoreStringNode> address(q_net_get_hash_string_value(*h, "address"));
            if (address) {
                addresses->push(address->stringRefSelf(), &xsink);
                if (xsink) {
                    xsink.clear();
                    return nullptr;
                }
            }
        }
    }

    if (!first || addresses->empty()) {
        return nullptr;
    }

    qore_hash_private* rh = qore_hash_private::get(**result);
    SimpleRefHolder<QoreStringNode> canonname(q_net_get_hash_string_value(*first, "canonname"));
    rh->setKeyValueIntern("name", canonname ? canonname->stringRefSelf() : new QoreStringNode(host));
    rh->setKeyValueIntern("aliases", new QoreListNode(stringTypeInfo));
    q_net_set_host_family(**result, first_family, 0);
    rh->setKeyValueIntern("addresses", addresses.release());

    return result.release();
}

static int q_net_hostbyaddr_sockaddr_from_string(ExceptionSink* xsink, const char* addr, int type,
        struct sockaddr_storage& sa, socklen_t& len) {
    type = q_get_af(type);
    memset(&sa, 0, sizeof(sa));

    void* dst = nullptr;
    if (type == AF_INET) {
        struct sockaddr_in* in = reinterpret_cast<struct sockaddr_in*>(&sa);
        in->sin_family = AF_INET;
        dst = &in->sin_addr;
        len = sizeof(struct sockaddr_in);
    } else if (type == AF_INET6) {
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&sa);
        in6->sin6_family = AF_INET6;
        dst = &in6->sin6_addr;
        len = sizeof(struct sockaddr_in6);
    } else {
        xsink->raiseException("GETHOSTBYADDR-ERROR",
            "%d is an invalid address type (valid types are AF_INET=%d, AF_INET6=%d)", type, AF_INET, AF_INET6);
        return -1;
    }

    int rc = inet_pton(type, addr, dst);
    if (rc == 0) {
        xsink->raiseException("GETHOSTBYADDR-ERROR", "'%s' is not a valid address for %s addresses", addr,
            type == AF_INET ? "AF_INET (IPv4)" : "AF_INET6 (IPv6)");
        return -1;
    }
    return rc < 0 ? -1 : 0;
}

static int q_net_hostbyaddr_sockaddr_from_raw(const char* addr, int len, int type, struct sockaddr_storage& sa,
        socklen_t& sa_len) {
    type = q_get_af(type);
    memset(&sa, 0, sizeof(sa));

    if (type == AF_INET) {
        if (len < static_cast<int>(sizeof(struct in_addr))) {
            return -1;
        }
        struct sockaddr_in* in = reinterpret_cast<struct sockaddr_in*>(&sa);
        in->sin_family = AF_INET;
        memcpy(&in->sin_addr, addr, sizeof(struct in_addr));
        sa_len = sizeof(struct sockaddr_in);
        return 0;
    }
    if (type == AF_INET6) {
        if (len < static_cast<int>(sizeof(struct in6_addr))) {
            return -1;
        }
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&sa);
        in6->sin6_family = AF_INET6;
        memcpy(&in6->sin6_addr, addr, sizeof(struct in6_addr));
        sa_len = sizeof(struct sockaddr_in6);
        return 0;
    }

    return -1;
}

//! Get host's IP addresses and info from name.
QoreHashNode* q_gethostbyname_to_hash(const char* host) {
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> addrs(
        qore_socket_resolve_addrinfo_asyncio(&xsink, host, nullptr, Q_AF_UNSPEC, AI_CANONNAME, Q_SOCK_STREAM, 0, -1),
        &xsink);
    if (xsink || !addrs || addrs->empty()) {
        xsink.clear();
        return nullptr;
    }

    return q_net_addrinfo_list_to_host_hash(host, **addrs);
}

//! Get host's IP address from name.
QoreStringNode* q_gethostbyname_to_string(const char* host) {
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> addrs(
        qore_socket_resolve_addrinfo_asyncio(&xsink, host, nullptr, Q_AF_UNSPEC, 0, Q_SOCK_STREAM, 0, -1), &xsink);
    if (xsink || !addrs || addrs->empty()) {
        xsink.clear();
        return nullptr;
    }

    ConstListIterator li(*addrs);
    while (li.next()) {
        const QoreHashNode* h = q_net_get_hash(li.getValue());
        if (!h) {
            continue;
        }
        SimpleRefHolder<QoreStringNode> address(q_net_get_hash_string_value(*h, "address"));
        if (address) {
            return address->stringRefSelf();
        }
    }

    return nullptr;
}

//! Get host's name from IP address.
char* q_gethostbyaddr(const char* addr, int len, int type) {
    struct sockaddr_storage sa;
    socklen_t sa_len = 0;
    if (q_net_hostbyaddr_sockaddr_from_raw(addr, len, type, sa, sa_len)) {
        return nullptr;
    }

    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> result(qore_socket_resolve_hostbyaddr_asyncio(&xsink, sa, sa_len, -1), &xsink);
    if (xsink || !result) {
        xsink.clear();
        return nullptr;
    }

    SimpleRefHolder<QoreStringNode> name(q_net_get_hash_string_value(**result, "name"));
    return name ? strdup(name->c_str()) : nullptr;
}

// thread-safe gethostbyaddr
QoreHashNode* q_gethostbyaddr_to_hash(ExceptionSink* xsink, const char* addr, int type) {
    struct sockaddr_storage sa;
    socklen_t len = 0;
    if (q_net_hostbyaddr_sockaddr_from_string(xsink, addr, type, sa, len)) {
        return nullptr;
    }

    return qore_socket_resolve_hostbyaddr_asyncio(xsink, sa, len, -1);
}

//! Get host's name from IP address.
QoreStringNode* q_gethostbyaddr_to_string(ExceptionSink* xsink, const char* addr, int type) {
    struct sockaddr_storage sa;
    socklen_t len = 0;
    if (q_net_hostbyaddr_sockaddr_from_string(xsink, addr, type, sa, len)) {
        return nullptr;
    }

    ExceptionSink lookup_xsink;
    ReferenceHolder<QoreHashNode> result(qore_socket_resolve_hostbyaddr_asyncio(&lookup_xsink, sa, len, -1),
        &lookup_xsink);
    if (lookup_xsink || !result) {
        lookup_xsink.clear();
        return nullptr;
    }

    SimpleRefHolder<QoreStringNode> name(q_net_get_hash_string_value(**result, "name"));
    return name ? name->stringRefSelf() : nullptr;
}

QoreListNode* q_getaddrinfo_to_list(ExceptionSink* xsink, const char* node, const char* service, int family, int flags, int socktype) {
    return qore_socket_resolve_addrinfo_asyncio(xsink, node, service, family, flags, socktype, 0, -1);
}

static void q_net_free_addrinfo(struct addrinfo* ai) {
    while (ai) {
        struct addrinfo* next = ai->ai_next;
        free(ai->ai_addr);
        free(ai->ai_canonname);
        free(ai);
        ai = next;
    }
}

static int q_net_append_addrinfo_node(ExceptionSink* xsink, struct addrinfo*& head, struct addrinfo*& tail,
        const QoreHashNode& h, int flags, int default_socktype, int default_protocol, bool has_svc) {
    SimpleRefHolder<QoreStringNode> address(q_net_get_hash_string_value(h, "address"));
    if (!address) {
        return 0;
    }

    int family = q_net_get_hash_int_value(h, "family", AF_UNSPEC);
    size_t addr_size;
    void* addr_dst;
    struct sockaddr* sa;
    if (family == AF_INET) {
        struct sockaddr_in* in = static_cast<struct sockaddr_in*>(calloc(1, sizeof(struct sockaddr_in)));
        if (!in) {
            xsink->outOfMemory();
            return -1;
        }
        in->sin_family = AF_INET;
        if (has_svc) {
            int port = q_net_get_hash_int_value(h, "port", 0);
            in->sin_port = htons(port);
        }
        addr_size = sizeof(struct sockaddr_in);
        addr_dst = &in->sin_addr;
        sa = reinterpret_cast<struct sockaddr*>(in);
    } else if (family == AF_INET6) {
        struct sockaddr_in6* in6 = static_cast<struct sockaddr_in6*>(calloc(1, sizeof(struct sockaddr_in6)));
        if (!in6) {
            xsink->outOfMemory();
            return -1;
        }
        in6->sin6_family = AF_INET6;
        if (has_svc) {
            int port = q_net_get_hash_int_value(h, "port", 0);
            in6->sin6_port = htons(port);
        }
        addr_size = sizeof(struct sockaddr_in6);
        addr_dst = &in6->sin6_addr;
        sa = reinterpret_cast<struct sockaddr*>(in6);
    } else {
        return 0;
    }

    if (inet_pton(family, address->c_str(), addr_dst) != 1) {
        free(sa);
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "invalid resolver address for %s: '%s'",
            q_af_to_str(family), address->c_str());
        return -1;
    }

    struct addrinfo* ai = static_cast<struct addrinfo*>(calloc(1, sizeof(struct addrinfo)));
    if (!ai) {
        free(sa);
        xsink->outOfMemory();
        return -1;
    }

    ai->ai_flags = flags;
    ai->ai_family = family;
    ai->ai_socktype = q_net_get_hash_int_value(h, "socktype", default_socktype);
    ai->ai_protocol = q_net_get_hash_int_value(h, "protocol", default_protocol);
    ai->ai_addrlen = addr_size;
    ai->ai_addr = sa;

    SimpleRefHolder<QoreStringNode> canonname(q_net_get_hash_string_value(h, "canonname"));
    if (canonname && *canonname->c_str()) {
        ai->ai_canonname = strdup(canonname->c_str());
        if (!ai->ai_canonname) {
            q_net_free_addrinfo(ai);
            xsink->outOfMemory();
            return -1;
        }
    }

    if (tail) {
        tail->ai_next = ai;
    } else {
        head = ai;
    }
    tail = ai;
    return 0;
}

static struct addrinfo* q_net_addrinfo_list_to_addrinfo(ExceptionSink* xsink, const QoreListNode& l, int flags,
        int socktype, int protocol, bool has_svc) {
    struct addrinfo* head = nullptr;
    struct addrinfo* tail = nullptr;

    unsigned cancel_check = 0;
    ConstListIterator li(l);
    while (li.next()) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "QoreAddrInfo::getInfo")) {
            q_net_free_addrinfo(head);
            return nullptr;
        }

        const QoreHashNode* h = q_net_get_hash(li.getValue());
        if (!h) {
            continue;
        }
        if (q_net_append_addrinfo_node(xsink, head, tail, *h, flags, socktype, protocol, has_svc)) {
            q_net_free_addrinfo(head);
            return nullptr;
        }
    }

    if (!head) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "async address resolution returned no usable addresses");
    }
    return head;
}

QoreAddrInfo::QoreAddrInfo() : ai(0), has_svc(false) {
}

QoreAddrInfo::~QoreAddrInfo() {
    clear();
}

void QoreAddrInfo::clear() {
    if (ai) {
        q_net_free_addrinfo(ai);
        ai = 0;
        has_svc = false;
    }
}

int QoreAddrInfo::getInfo(ExceptionSink* xsink, const char* node, const char* service, int family, int flags, int socktype, int protocol) {
    family = q_get_af(family);
    socktype = q_get_sock_type(socktype);

    if (ai)
        clear();

    ExceptionSink local_xsink;
    ExceptionSink* real_xsink = xsink ? xsink : &local_xsink;
    ReferenceHolder<QoreListNode> addrs(qore_socket_resolve_addrinfo_asyncio(real_xsink, node, service, family,
        flags, socktype, protocol, -1), real_xsink);
    if (*real_xsink) {
        if (!xsink) {
            local_xsink.clear();
        }
        return -1;
    }
    if (!addrs) {
        if (xsink) {
            xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "async address resolution returned no result");
        }
        return -1;
    }

    has_svc = service;
    ai = q_net_addrinfo_list_to_addrinfo(real_xsink, **addrs, flags, socktype, protocol, has_svc);
    if (*real_xsink) {
        clear();
        if (!xsink) {
            local_xsink.clear();
        }
        return -1;
    }

    return 0;
}

QoreListNode* QoreAddrInfo::getList() const {
    if (!ai)
        return 0;

    ReferenceHolder<QoreListNode> l(new QoreListNode(autoHashTypeInfo), nullptr);

    for (struct addrinfo* p = ai; p; p = p->ai_next) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        qore_hash_private* hh = qore_hash_private::get(**h);

        const char* family = q_af_to_str(p->ai_family);

        if (p->ai_canonname && *p->ai_canonname)
            hh->setKeyValueIntern("canonname", new QoreStringNode(p->ai_canonname));

        QoreStringNode* addr = q_addr_to_string2(p->ai_addr);
        if (addr) {
            hh->setKeyValueIntern("address", addr);
            hh->setKeyValueIntern("address_desc", getAddressDesc(p->ai_family, addr->getBuffer()));
        }

        hh->setKeyValueIntern("family", p->ai_family);
        hh->setKeyValueIntern("familystr", new QoreStringNode(family));
        hh->setKeyValueIntern("socktype", p->ai_socktype);
        hh->setKeyValueIntern("protocol", p->ai_protocol);
        hh->setKeyValueIntern("addrlen", p->ai_addrlen);
        if (has_svc) {
            int port = q_get_port_from_addr(p->ai_addr);
            if (port != -1) {
                hh->setKeyValueIntern("port", port);
            }
        }

        l->push(h.release(), nullptr);
    }

    return l.release();
}

const char* QoreAddrInfo::getFamilyName(int family) {
    return q_af_to_str(q_get_af(family));
}

QoreStringNode* QoreAddrInfo::getAddressDesc(int family, const char* addr) {
    family = q_get_af(family);

    QoreStringNode* str = new QoreStringNode;
    switch (family) {
        case AF_INET:
            str->sprintf("ipv4(%s)", addr);
            break;
        case AF_INET6:
            str->sprintf("ipv6[%s]", addr);
            break;
        // process mac addresses if possible
#ifdef AF_PACKET
        case AF_PACKET:
#endif
#ifdef AF_LINK
        case AF_LINK:
#endif
#if defined(AF_PACKET) || defined(AF_LINK)
            str->sprintf("mac<%s>", addr);
            break;
#endif
        default:
            str->sprintf("%s:%s", getFamilyName(family), addr);
            break;
    }
    return str;
}

void* qore_get_in_addr(struct sockaddr *sa) {
    switch (sa->sa_family) {
        case AF_INET:
            return &(((struct sockaddr_in*)sa)->sin_addr);
        case AF_INET6:
            return &(((struct sockaddr_in6*)sa)->sin6_addr);
    }
    assert(false);
    return nullptr;
}

size_t qore_get_in_len(struct sockaddr *sa) {
    switch (sa->sa_family) {
        case AF_INET:
            return sizeof(struct sockaddr_in);
        case AF_INET6:
            return sizeof(struct sockaddr_in6);
    }
    assert(false);
    return 0;
}
