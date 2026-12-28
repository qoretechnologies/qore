# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SensitiveOptionAudit.qc the audit of the options that hold credentials and are not declared sensitive

/** SensitiveOptionAudit.qc Copyright 2026 Qore Technologies, s.r.o.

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
*/

#! the DataProvider namespace
public namespace DataProvider {
#! An option that looks like it holds a credential and is not declared sensitive
/** @see SensitiveOptionAudit

    @since %DataProvider 3.23
*/
public hashdecl SensitiveOptionFinding {
    #! what declares the option: a connection scheme or a data provider factory
    string owner;

    #! where the declaration was read (ex: \c "registered scheme", \c "connection", \c "constructor_options")
    string source;

    #! the name of the option, or an empty string for a finding about the owner (such as a connection that cannot be
    #! created to check its own declaration)
    string option;

    #! why the option is reported
    string reason;
}

#! Finds the options that hold credentials and are not declared sensitive (\c sensitive: True)
/** The values of the options that are declared sensitive are masked wherever options are shown (the information of
    a connection, its ping results, logs and user interfaces); an option that holds a credential but is not declared
    sensitive is shown.  These checks are structural: a test of a module runs them on the metadata that the module
    registers, so that a new option that is declared wrongly fails the module's tests.

    An option is taken to hold a credential:
    - by its name: the name is split into words at characters other than letters and digits and at the case changes
      of camel case (\c sharedAccessSignature: \c shared, \c access, \c signature), and the option holds a
      credential if a word is one of @ref CredentialWords, or if consecutive words joined are one of
      @ref CredentialCompounds (\c connection_string, \c apiKey), unless the last word is one of
      @ref DescriptiveLastWords: a word that makes the name describe something about a credential rather than hold
      one (\c token_url, \c ssl_key_location, \c auth_method, \c token_type, \c key_id); words are matched whole,
      so \c keyspace, \c author, \c passive and \c master_keyspace do not match (see qore#8811 for the false
      positives of matching substrings), but without the digits at their ends too (\c password2, \c apiKey1)
    - by its name whatever its last word: consecutive words joined are one of @ref CredentialValueCompounds, names
      whose last word would describe something else but whose value holds the credential (\c auth_header,
      \c sas_url, \c session_id)
    - by its type: the name of the type, read as a name as above, holds a credential (\c SSLPrivateKey), or the
      option's \c ui_type is \c "password"

    A hash option whose name has one of @ref HeaderWords as a word (\c headers, \c ping_headers) is reported unless it
    declares which of its entries are sensitive (\c sensitive_entries, see @ref SensitiveOptionEntries) or is declared
    sensitive as a whole: any of its entries can be a credential.  An option whose name holds a credential by the rules
    above (\c cookies, \c auth_headers) must be declared sensitive as a whole.

    The options whose values cannot be credentials are not reported: those of the types \c bool, \c boolean,
    \c int, \c integer, \c softint, \c float, \c number, \c date and \c timeout.  Names that look like credentials
    but are not are allowed explicitly, each with its reason: @ref DefaultAllowedOptions and the names that a caller
    gives.

    @par Example:
    @code{.py}
list<hash<SensitiveOptionFinding>> findings = SensitiveOptionAudit::checkOptions("my-scheme", "registered scheme",
    options);
assertEq((), findings);
    @endcode

    @see @ref ConnectionProvider::ConnectionSchemeOptionAudit "ConnectionSchemeOptionAudit" for the check of the
    registered connection schemes

    @since %DataProvider 3.23
*/
public class SensitiveOptionAudit {
    public {
        #! The words of option names that hold credentials
        const CredentialWords = {
            "apikey": True,
            "auth": True,
            "authorization": True,
            "bearer": True,
            "conninfo": True,
            "connstr": True,
            "cookie": True,
            "cookies": True,
            "credential": True,
            "credentials": True,
            "creds": True,
            "datasource": True,
            "dsn": True,
            "jaas": True,
            "jwt": True,
            "key": True,
            "keys": True,
            "keystore": True,
            "otp": True,
            "pass": True,
            "passphrase": True,
            "passwd": True,
            "password": True,
            "pin": True,
            "private": True,
            "privatekey": True,
            "pwd": True,
            "sas": True,
            "secret": True,
            "secrets": True,
            "session": True,
            "sessionid": True,
            "sig": True,
            "signature": True,
            "ticket": True,
            "token": True,
            "tokens": True,
        };

        #! Joined words of option names that hold credentials
        const CredentialCompounds = (
            "accesskey",
            "accesstoken",
            "apikey",
            "authtoken",
            "basicauth",
            "clientsecret",
            "connectionstring",
            "masterkey",
            "privatekey",
            "refreshtoken",
            "secretkey",
            "sessionid",
            "sharedaccess",
            "signingkey",
        );

        #! Last words of option names that describe something about a credential rather than hold one
        const DescriptiveLastWords = {
            "alg": True,
            "algorithm": True,
            "algorithms": True,
            "column": True,
            "columns": True,
            "endpoint": True,
            "expiration": True,
            "expiry": True,
            "factor": True,
            "field": True,
            "fields": True,
            "file": True,
            "header": True,
            "hint": True,
            "id": True,
            "ids": True,
            "interval": True,
            "jitter": True,
            "length": True,
            "lifetime": True,
            "location": True,
            "mechanism": True,
            "method": True,
            "methods": True,
            "mode": True,
            "name": True,
            "names": True,
            "path": True,
            "policy": True,
            "size": True,
            "timeout": True,
            "ttl": True,
            "type": True,
            "types": True,
            "uri": True,
            "url": True,
            "window": True,
        };

        #! The words of the names of hash options whose entries can be credentials
        /** @since %DataProvider 3.65
        */
        const HeaderWords = {
            "cookie": True,
            "cookies": True,
            "hdr": True,
            "hdrs": True,
            "header": True,
            "headers": True,
        };

        #! The types of options whose values cannot be credentials
        const NonCredentialTypes = {
            "bool": True,
            "boolean": True,
            "date": True,
            "float": True,
            "int": True,
            "integer": True,
            "number": True,
            "softint": True,
            "timeout": True,
        };

        #! The names of the types of plain values by their type codes
        const PlainTypeNames = {
            NT_BOOLEAN: "bool",
            NT_DATE: "date",
            NT_FLOAT: "float",
            NT_HASH: "hash",
            NT_INT: "int",
            NT_LIST: "list",
            NT_NUMBER: "number",
            NT_STRING: "string",
        };

        #! Words that, joined, make a name hold a credential whatever its last word
        /** The last word of these names is one of @ref DescriptiveLastWords, but their values hold the credential:
            the value of an authorization header, a URL with a signature, a session identifier
        */
        const CredentialValueCompounds = (
            "authheader", "authorizationheader", "bearerheader", "tokenheader", "sasurl", "sasuri", "signedurl",
            "presignedurl", "sessionid", "clientassertion",
        );

        #! Option names that look like credentials but do not hold one: name -> reason
        const DefaultAllowedOptions = {
            "custom_token_auth": "the name of the authentication method of custom token requests",
            "expected_host_key": "the public host key that the server must present",
            "host_key_sha256": "the SHA-256 fingerprint of the public host key that the server must present",
            "key.deserializer": "the name of the class that deserializes the keys of Kafka records",
            "key.serializer": "the name of the class that serializes the keys of Kafka records",
            "negotiate_credential_cache": "the location of a Kerberos credential cache",
            "oauth2_auth_args": "the parameters of the OAuth2 authorization (consent) URL, which a browser shows",
            "primary_key": "the names of the columns of the primary key of a table",
            "rest_body_auth_error_check": "the values of a response body that mark an authentication error",
        };
    }

    #! Returns the words of an option name, in lower case
    /** The name is split at characters other than letters and digits and at the case changes of camel case:
        \c sharedAccessSignature gives \c shared, \c access, \c signature; \c HTTPSProxy gives \c https, \c proxy

        @param name the option name

        @return the words of the name, in lower case
    */
    static list<string> getNameWords(string name) {
        list<string> rv = ();
        # the runs of letters and digits
        foreach string part in ((name =~ x/([A-Za-z0-9]+)/g) ?? ()) {
            # a lower-case letter or digit followed by an upper-case letter: fooBar -> foo Bar
            part =~ s/([a-z0-9])([A-Z])/$1 $2/g;
            # an upper-case run followed by a capitalized word: HTTPSProxy -> HTTPS Proxy
            part =~ s/([A-Z]+)([A-Z][a-z])/$1 $2/g;
            rv += part.lwr().split(" ");
        }
        return rv;
    }

    #! Returns @ref True if the name of an option says that it holds a credential
    /** @param name the option name

        @return @ref True if the name holds a credential (see @ref SensitiveOptionAudit); explicitly allowed names are
        not considered here
    */
    static bool isCredentialName(string name) {
        list<string> words = SensitiveOptionAudit::getNameWords(name);
        if (!words) {
            return False;
        }
        if (SensitiveOptionAudit::hasCompound(words, CredentialValueCompounds)) {
            return True;
        }
        if (DescriptiveLastWords{words.last()}) {
            return False;
        }
        foreach string word in (words) {
            if (CredentialWords{word}) {
                return True;
            }
        }
        if (SensitiveOptionAudit::hasCompound(words, CredentialCompounds)) {
            return True;
        }
        # the same words without the digits at their ends: password2, apiKey1
        list<string> plain = (select (map regex_subst($1, "[0-9]+$", ""), words), $1.val()) ?? ();
        if (plain == words) {
            return False;
        }
        foreach string word in (plain) {
            if (CredentialWords{word}) {
                return True;
            }
        }
        return SensitiveOptionAudit::hasCompound(plain, CredentialValueCompounds)
            || SensitiveOptionAudit::hasCompound(plain, CredentialCompounds);
    }

    #! Returns @ref True if the type of an option says that it holds a credential
    /** @param type the type of the option: a type name, an @ref AbstractDataProviderType, or a list of them
        @param ui_type the user interface type of the option, if any

        @return @ref True if the option's \a ui_type is \c "password", or if the name of its type, read as a name,
        holds a credential (\c SSLPrivateKey)
    */
    static bool isCredentialType(auto type, *string ui_type) {
        if (ui_type == "password") {
            return True;
        }
        foreach string name in (SensitiveOptionAudit::getTypeNames(type)) {
            if (SensitiveOptionAudit::isCredentialName(name)) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if an option looks like it holds a credential
    /** @param name the option name
        @param info the option's declaration (a @ref ConnectionProvider::ConnectionOptionInfo "ConnectionOptionInfo"
        or a @ref DataProviderOptionInfo hash, or any hash with the \c type and \c ui_type keys)

        @return @ref True if the option's name or type says that it holds a credential and its type is not one of
        @ref NonCredentialTypes
    */
    static bool isCredentialOption(string name, *hash<auto> info) {
        list<string> types = SensitiveOptionAudit::getTypeNames(info.type);
        if (types && (foldl $1 && $2, (map NonCredentialTypes{$1} ?? False, types))) {
            return False;
        }
        return SensitiveOptionAudit::isCredentialName(name)
            || SensitiveOptionAudit::isCredentialType(info.type, info.ui_type);
    }

    #! Returns @ref True if an option is a hash of headers or cookies, any of which can be a credential
    /** @param name the option name
        @param info the option's declaration (see isCredentialOption())

        @return @ref True if one of the option's types takes a hash (a hash type, \c any or \c auto) and its name has
        one of @ref HeaderWords as a word

        @since %DataProvider 3.65
    */
    static bool isHeaderOption(string name, *hash<auto> info) {
        list<string> types = SensitiveOptionAudit::getTypeNames(info.type);
        if (!inlist("hash", types) && !inlist("any", types) && !inlist("auto", types)) {
            return False;
        }
        foreach string word in (SensitiveOptionAudit::getNameWords(name)) {
            if (HeaderWords{word}) {
                return True;
            }
        }
        return False;
    }

    #! Checks a hash of option declarations
    /** @param owner what declares the options (a connection scheme or a data provider factory), for the findings
        @param source where the declarations were read, for the findings
        @param options the option declarations: name -> declaration (a
        @ref ConnectionProvider::ConnectionOptionInfo "ConnectionOptionInfo" or a @ref DataProviderOptionInfo hash)
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DefaultAllowedOptions)

        @return a finding for each option that looks like it holds a credential, is not declared sensitive and is
        not allowed, and for each hash of headers or cookies that does not declare its sensitive entries either, or
        declares them with another rule than the one for headers, sorted by name
    */
    static list<hash<SensitiveOptionFinding>> checkOptions(string owner, string source, *hash<auto> options,
            *hash<string, string> allowed) {
        list<hash<SensitiveOptionFinding>> rv = ();
        foreach string name in (sort(keys options)) {
            *hash<auto> info = options{name};
            if (info.sensitive || DefaultAllowedOptions{name} || allowed{name}) {
                continue;
            }
            if (SensitiveOptionAudit::isCredentialOption(name, info)) {
                rv += <SensitiveOptionFinding>{
                    "owner": owner,
                    "source": source,
                    "option": name,
                    "reason": "looks like it holds a credential (by its name or type) and is not declared sensitive",
                };
            } else if (info.sensitive_entries.rule != SensitiveOptionEntries::RuleHttpHeaders
                && SensitiveOptionAudit::isHeaderOption(name, info)) {
                rv += <SensitiveOptionFinding>{
                    "owner": owner,
                    "source": source,
                    "option": name,
                    "reason": info.sensitive_entries
                        ? sprintf("is a hash of headers or cookies and declares its sensitive entries with the rule %y "
                            "instead of %y", info.sensitive_entries.rule, SensitiveOptionEntries::RuleHttpHeaders)
                        : "is a hash of headers or cookies and does not declare its sensitive entries "
                            "(sensitive_entries)",
                };
            }
        }
        return rv;
    }

    #! Checks the options of the data providers of the registered data provider factories
    /** Checks every hash of option declarations (each key of @ref DataProviderInfo whose name ends in \c _options:
        the constructor, create, upsert, search, request, child, field, message and pipeline options) of the root data
        providers of the registered factories (see @ref DataProvider::listFactories()); the child providers are not
        created, as they need connections to be created.

        @param filter if given, only the factories for which it returns @ref True are checked; called with the name
        of each factory
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DefaultAllowedOptions)

        @return a finding for each option that looks like it holds a credential and is not declared sensitive, and
        for each factory whose information cannot be read
    */
    static list<hash<SensitiveOptionFinding>> checkDataProviderFactories(*code filter,
            *hash<string, string> allowed) {
        list<hash<SensitiveOptionFinding>> rv = ();
        foreach string name in (sort(DataProvider::listFactories() ?? ())) {
            if (filter && !filter(name)) {
                continue;
            }
            hash<DataProviderFactoryInfo> info;
            try {
                info = DataProvider::getFactoryEx(name).getInfo();
            } catch (hash<ExceptionInfo> ex) {
                rv += <SensitiveOptionFinding>{
                    "owner": name,
                    "source": "factory",
                    "option": "",
                    "reason": sprintf("the information of the factory cannot be read: %s: %s", ex.err, ex.desc),
                };
                continue;
            }
            rv += SensitiveOptionAudit::checkDataProviderInfo(name, info.provider_info, allowed);
        }
        return rv;
    }

    #! Checks the option declarations of a data provider
    /** @param owner what declares the options (a data provider factory or a data provider), for the findings
        @param info the information of the data provider; every hash of option declarations in it is checked (each
        key whose name ends in \c _options: the constructor, create, upsert, search, request, child, field, message
        and pipeline options)
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DefaultAllowedOptions)

        @return a finding for each option that looks like it holds a credential and is not declared sensitive; the
        \c source of a finding is the key of its options in \a info
    */
    static list<hash<SensitiveOptionFinding>> checkDataProviderInfo(string owner, hash<DataProviderInfo> info,
            *hash<string, string> allowed) {
        list<hash<SensitiveOptionFinding>> rv = ();
        foreach string key in (sort(keys info)) {
            if (key =~ /_options$/ && info{key}.typeCode() == NT_HASH) {
                rv += SensitiveOptionAudit::checkOptions(owner, key, info{key}, allowed);
            }
        }
        return rv;
    }

    #! Returns the names of the types of an option, in lower case, without "*" and namespaces
    private static list<string> getTypeNames(auto type) {
        list<string> rv = ();
        foreach auto t in (type) {
            string name;
            if (t.typeCode() == NT_STRING) {
                name = t;
            } else if (t instanceof QoreUnionDataType) {
                rv += SensitiveOptionAudit::getTypeNames(cast<QoreUnionDataType>(t).getUnionTypes());
                continue;
            } else if (t instanceof AbstractDataProviderType) {
                AbstractDataProviderType dtype = cast<AbstractDataProviderType>(t);
                # a type of plain values can have any name, such as the one of the schema that describes it
                name = PlainTypeNames{dtype.getBaseTypeCode()} ?? dtype.getName();
            } else {
                continue;
            }
            # "*string" -> "string", "Qore::SSLPrivateKey" -> "SSLPrivateKey", "hash<auto>" -> "hash"
            name =~ s/^\*//;
            name =~ s/<.*$//;
            name =~ s/^.*:://;
            rv += name;
        }
        return rv;
    }

    #! Returns @ref True if consecutive words of a name, joined, are one of the given compounds
    /** Words are matched whole: \c master_keyspace does not hold \c masterkey
    */
    private static bool hasCompound(list<string> words, list<string> compounds) {
        hash<string, bool> set = map {$1: True}, compounds;
        # no longer text is joined, so that the work grows only with the length of the name
        int longest = max(map $1.length(), compounds);
        int n = words.size();
        for (int i = 0; i < n; ++i) {
            string joined = words[i];
            for (int j = i + 1; j < n; ++j) {
                joined += words[j];
                if (joined.length() > longest) {
                    break;
                }
                if (set{joined}) {
                    return True;
                }
            }
        }
        return False;
    }
}
}
