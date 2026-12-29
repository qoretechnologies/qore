# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectionSchemeOptionAudit.qc the audit of the sensitive options of connection schemes

/** ConnectionSchemeOptionAudit.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the ConnectionProvider namespace
public namespace ConnectionProvider {
#! How the audit creates a connection of a scheme to read the connection's own declaration of its options
/** @since %ConnectionProvider 3.7
*/
public hashdecl ConnectionSchemeAuditCreateInfo {
    #! the URL of the connection; default: \c "<scheme>://localhost"
    *string url;

    #! the options of the connection; default: a value of its type for each required option
    *hash<auto> opts;
}

#! Finds the options of connection schemes that hold credentials and are not declared sensitive
/** The values of the options that a connection declares sensitive are masked in its information and its ping
    results (see @ref ConnectionProvider::AbstractConnection::getInfo() "AbstractConnection::getInfo()"); the
    declarations that the masking reads are those of the connection itself
    (@ref ConnectionProvider::AbstractConnection::getConnectionSchemeInfo() "getConnectionSchemeInfo()"), which can
    differ from the declarations of the registered scheme.  The audit therefore checks both: the options of the
    registered scheme, and those of a connection of the scheme that it creates; a scheme whose connection it cannot
    create is reported (give it the URL and options to create one with).

    The rule that tells whether an option holds a credential is that of
    @ref DataProvider::SensitiveOptionAudit "SensitiveOptionAudit".

    A test of a module that registers connection schemes checks them, so that a new option that holds a credential
    and is not declared sensitive fails the test:
    @code{.py}
list<hash<DataProvider::SensitiveOptionFinding>> findings = ConnectionSchemeOptionAudit::checkRegisteredSchemes(
    bool sub (string scheme, hash<ConnectionSchemeInfo> info) { return info.cls.getModuleName() == "MyModule"; });
assertEq((), findings);
    @endcode

    @since %ConnectionProvider 3.7
*/
public class ConnectionSchemeOptionAudit {
    private {
        #! the types of values that cannot be credentials
        const NonCredentialValueTypes = {
            NT_BOOLEAN: True,
            NT_INT: True,
            NT_FLOAT: True,
            NT_NUMBER: True,
            NT_DATE: True,
            NT_NOTHING: True,
        };
    }

    #! Checks one connection scheme
    /** Checks the options of the registered scheme and those of a connection of the scheme that it creates (which is
        not connected)

        @param scheme the scheme
        @param info the information of the registered scheme
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DataProvider::SensitiveOptionAudit::DefaultAllowedOptions)
        @param create how to create the connection, if the default URL and options do not create one

        @return a finding for each option that looks like it holds a credential and is not declared sensitive by the
        registered scheme or by the connection, and one if the connection cannot be created
    */
    static list<hash<DataProvider::SensitiveOptionFinding>> checkScheme(string scheme, hash<ConnectionSchemeInfo> info,
            *hash<string, string> allowed, *hash<ConnectionSchemeAuditCreateInfo> create) {
        list<hash<DataProvider::SensitiveOptionFinding>> rv = DataProvider::SensitiveOptionAudit::checkOptions(scheme,
            "registered scheme", info.options, allowed);
        hash<ConnectionSchemeInfo> own;
        AbstractConnection conn;
        try {
            conn = ConnectionSchemeOptionAudit::createConnection(scheme, info, create);
            # the connection's own declaration of its options, which the masking reads
            own = cast<AbstractConnection>(conn).getConnectionSchemeInfo();
        } catch (hash<ExceptionInfo> ex) {
            rv += <DataProvider::SensitiveOptionFinding>{
                "owner": scheme,
                "source": "connection",
                "option": "",
                "reason": sprintf("no connection of the scheme can be created to check its own declarations (give "
                    "the URL and options to create one with), or it cannot give them: %s: %s", ex.err, ex.desc),
            };
            return rv;
        }
        foreach hash<DataProvider::SensitiveOptionFinding> finding in (
                DataProvider::SensitiveOptionAudit::checkOptions(scheme, "connection", own.options, allowed)) {
            # each option once: one that neither declares sensitive is reported for the registered scheme
            if (!(select rv, $1.option == finding.option)) {
                rv += finding;
            }
        }
        # the options that the connection shows
        foreach hash<DataProvider::SensitiveOptionFinding> finding in (ConnectionSchemeOptionAudit::checkConnection(
                scheme, conn, allowed)) {
            if (!(select rv, $1.option == finding.option)) {
                rv += finding;
            }
        }
        # an option that the registered scheme declares sensitive is masked only if the connection declares it too
        foreach string name in (sort(keys info.options)) {
            if (own.options{name}.sensitive || (select rv, $1.option == name)) {
                continue;
            }
            if (!info.options{name}.sensitive && info.options{name}.sensitive_entries
                    && own.options{name}.sensitive_entries != info.options{name}.sensitive_entries) {
                rv += <DataProvider::SensitiveOptionFinding>{
                    "owner": scheme,
                    "source": "connection",
                    "option": name,
                    "reason": "the registered scheme declares which of its entries are sensitive, but the connection "
                        "does not declare the same, and its entries may not be masked",
                };
            }
            if (info.options{name}.sensitive) {
                rv += <DataProvider::SensitiveOptionFinding>{
                    "owner": scheme,
                    "source": "connection",
                    "option": name,
                    "reason": "the registered scheme declares it sensitive, but the connection does not, and its "
                        "value is not masked",
                };
            }
        }
        return rv;
    }

    #! Checks the options that a connection shows
    /** Checks the options of the information that the connection shows (@ref AbstractConnection::getInfo() without
        the \c with_passwords option, whose options its getSafeOptions() gives): an option whose name holds a
        credential (see @ref DataProvider::SensitiveOptionAudit::isCredentialName()) must not be shown.  Unlike
        checkScheme(), it checks the values that the connection has, so it also finds the options that the connection
        shows but does not declare (ex: a connection that keeps the options of another); a declared option is judged
        by its declaration (see @ref DataProvider::SensitiveOptionAudit::isCredentialOption()), one that is not
        declared by its name and the type of its value (a boolean, number or date is not a credential)

        @param owner what the connection is, for the findings
        @param conn the connection
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DataProvider::SensitiveOptionAudit::DefaultAllowedOptions)

        @return a finding for each option that the connection shows and whose name holds a credential, and one if the
        information cannot be read

        @since %ConnectionProvider 3.7
    */
    static list<hash<DataProvider::SensitiveOptionFinding>> checkConnection(string owner, AbstractConnection conn,
            *hash<string, string> allowed) {
        *hash<auto> shown;
        *hash<auto> declared;
        try {
            shown = conn.getInfo().opts;
            declared = conn.getConnectionSchemeInfo().options;
        } catch (hash<ExceptionInfo> ex) {
            return (<DataProvider::SensitiveOptionFinding>{
                "owner": owner,
                "source": "safe information",
                "option": "",
                "reason": sprintf("the information of the connection cannot be read: %s: %s", ex.err, ex.desc),
            },);
        }
        list<hash<DataProvider::SensitiveOptionFinding>> rv = ();
        foreach string name in (sort(keys shown)) {
            if (DataProvider::SensitiveOptionAudit::DefaultAllowedOptions{name} || allowed{name}) {
                continue;
            }
            # a declared option by its declaration; one that is not declared by its name and the type of its value
            if (declared{name}
                ? DataProvider::SensitiveOptionAudit::isCredentialOption(name, declared{name})
                : (DataProvider::SensitiveOptionAudit::isCredentialName(name)
                    && !NonCredentialValueTypes{shown{name}.typeCode()})) {
                rv += <DataProvider::SensitiveOptionFinding>{
                    "owner": owner,
                    "source": "safe information",
                    "option": name,
                    "reason": "the connection shows its value in the information that it gives without passwords",
                };
            }
        }
        return rv;
    }

    #! Checks the registered connection schemes
    /** Loads the schemes that are registered for loading on demand (see
        @ref ConnectionProvider::ConnectionSchemeCache::getLoadAll() "ConnectionSchemeCache::getLoadAll()") and
        checks each with checkScheme()

        @param filter if given, only the schemes for which it returns @ref True are checked; called with the name of
        each scheme and its information (ex: to check only the schemes of the classes of a module, compare
        \c info.cls.getModuleName())
        @param allowed more option names that look like credentials but do not hold one: name -> reason (with
        @ref DataProvider::SensitiveOptionAudit::DefaultAllowedOptions)
        @param create how to create the connections of schemes that the default URL and options do not create one
        for: scheme -> creation information

        @return the findings of all the schemes checked
    */
    static list<hash<DataProvider::SensitiveOptionFinding>> checkRegisteredSchemes(*code filter,
            *hash<string, string> allowed, *hash<string, hash<ConnectionSchemeAuditCreateInfo>> create) {
        list<hash<DataProvider::SensitiveOptionFinding>> rv = ();
        hash<string, hash<ConnectionSchemeInfo>> all = ConnectionSchemeCache::getLoadAll();
        foreach string scheme in (sort(keys all)) {
            if (filter && !filter(scheme, all{scheme})) {
                continue;
            }
            rv += ConnectionSchemeOptionAudit::checkScheme(scheme, all{scheme}, allowed, create{scheme});
        }
        return rv;
    }

    #! Creates a connection of a scheme that is not connected
    private static AbstractConnection createConnection(string scheme, hash<ConnectionSchemeInfo> info,
            *hash<ConnectionSchemeAuditCreateInfo> create) {
        string url = create.url ?? (scheme + "://localhost");
        hash<auto> opts = create.opts ?? ConnectionSchemeOptionAudit::getRequiredOptions(info);
        hash<auto> attr = {"monitor": False};
        try {
            return info.cls.newObject("audit", "audit", url, attr, opts);
        } catch (hash<ExceptionInfo> ex) {
            # a connection class that only has the constructor that takes a configuration hash
            if (ex.err != "RUNTIME-OVERLOAD-ERROR") {
                rethrow;
            }
        }
        return info.cls.newObject({"name": "audit", "desc": "audit", "url": url, "opts": opts}, attr);
    }

    #! Returns a value for each required option of a scheme: its first allowed value, or a value of its type
    private static hash<auto> getRequiredOptions(hash<ConnectionSchemeInfo> info) {
        hash<auto> rv = {};
        foreach string req in ((info.required_options ?? "").split(",")) {
            # the first of alternatives
            string name = trim(req.split("|")[0]);
            *hash<ConnectionOptionInfo> opt = info.options{name};
            if (!opt) {
                continue;
            }
            if (opt.allowed_values) {
                rv{name} = opt.allowed_values[0].value;
                continue;
            }
            switch (opt.type) {
                case /bool/: rv{name} = True; break;
                case /^\*?(int|integer|softint|timeout|number|float)$/: rv{name} = 1; break;
                case /hash/: rv{name} = {"audit": "audit"}; break;
                case /list/: rv{name} = ("audit",); break;
                default: rv{name} = "audit";
            }
        }
        return rv;
    }
}
}
