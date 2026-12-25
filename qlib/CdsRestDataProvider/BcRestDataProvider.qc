# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore BcRestDataProvider class definition

/** BcRestDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the CdsRestDataProvider module
public namespace CdsRestDataProvider {
#! The Business Central REST data provider class
public class BcRestDataProvider inherits CdsRestDataProviderBase {
    public {
        #! Business Central-specific constructor options
        const ConstructorOptions = BcBaseConstructorOptions + {
            "api": <DataProviderOptionInfo>{
                "display_name": "API version",
                "short_desc": "Sets the API version to use",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Sets the Business Central API version to use",
                "default_value": CdsRestClient::BusinessCentralProfile.default_api_version,
            },
            "instance_type": <DataProviderOptionInfo>{
                "display_name": "Instance type",
                "short_desc": "Business Central instance type",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Business Central instance type (e.g., 'sandbox', 'production', or environment GUID)",
                "required": True,
            },
        };

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "BcRestDataProvider",
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "children_can_support_apis": False,
            "children_can_support_records": True,
            "children_can_support_observers": False,
        };
    }

    private:internal {
        #! the process-wide registry of child data providers; private:internal, so that only this class
        #! changes it (qore#6744)
        static hash<string, code> dynamic_children = {};

        #! The owners given for the children in @ref dynamic_children; changed together with it
        static hash<string, string> dynamic_child_owners = {};

        #! Held when @ref dynamic_children and @ref dynamic_child_owners are changed, never when a generator runs
        /** Readers take the hash once and work on that value
        */
        static Mutex dynamic_child_lock();
    }

    private {
        const ChildMap = {
            "companies": Class::forName("CdsRestDataProvider::BcCompaniesDataProvider"),
        };
    }

    #! Creates the object from the arguments
    /** @param rest the REST client for API calls

        @since CdsRestDataProvider 2.2
    */
    constructor(CdsRestClient::CdsRestClientIo rest) : CdsRestDataProviderBase(rest) {
    }

    #! Creates the object from the arguments
    /** @param rest a synchronous REST client; API calls are made with a
        @ref CdsRestClient::CdsRestClientIo "CdsRestClientIo" created with its options and connection path by
        @ref CdsRestDataProviderBase::getAsyncClient()
    */
    constructor(CdsRestClient::CdsRestClient rest) : CdsRestDataProviderBase(rest) {
    }

    #! Creates the object from the arguments
    constructor(CdsRestClient::BusinessCentralRestConnection conn) : CdsRestDataProviderBase(conn) {
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        bool auto_config = DataProvider::getAutoConfig();
        if (auto_config) {
            # "auto!": a caller's literal option hash may be narrowed, e.g. to hash<string, hash<string, string>>
            # for {"cdsrestclient_options": {...}}, and adding a string option would then raise RUNTIME-TYPE-ERROR
            # instead of the real configuration error
            *hash<auto!> opts = options;
            map opts{$1.key} = ENV{$1.value}, BcEnvOptions.pairIterator(),
                exists ENV{$1.value} && !exists opts{$1.key};
            options = opts;
        }
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.cdsrestclient) {
            rest = CdsRestDataProviderBase::getClientFromOption(copts.cdsrestclient);
        } else {
            rest = new BusinessCentralRestClientIo(getClientOptions(copts));
        }
    }

    #! Returns the data provider name
    string getName() {
        return "/";
    }

    #! Registers a child data provider
    /** @param name the child's name
        @param generator code to generate the child; prototype: sub (string name, AbstractConnection conn) {}
        @param owner a name for the owner of the registration, which deregisterChild() needs to remove the child

        A child that is already registered under the same name is replaced, also if it has another owner.

        @throw SANDBOX-REGISTRATION-ERROR code that is restricted or acts for restricted code cannot register a child
        generator: the registry is process-wide (see @ref sandbox_process_wide_registries); code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
    */
    static registerChild(string name, code generator, *string owner) [dom=PROCESS_CONTROL] {
        # the generator runs for every caller that browses the provider, with its connection
        SandboxManager::checkProcessWideRegistrationOf("register a child data provider generator", generator);
        # destroyed after the lock is released: the destructor of an object that it holds can use the registry
        *code previous;
        AutoLock al(dynamic_child_lock);
        # one assignment: readers take no lock, so they must find the old generator or the new one; it also keeps the
        # child's place in the list
        previous = dynamic_children{name};
        dynamic_children{name} = generator;
        if (exists owner) {
            dynamic_child_owners{name} = owner;
        } else {
            remove dynamic_child_owners{name};
        }
    }

    #! Removes a child data provider registered with registerChild()
    /** The child is no longer listed or found; a provider that has already been created for it is not affected.

        @param name the child's name
        @param owner the owner given to registerChild()

        @return @ref True if the child was removed, @ref False if no child is registered under this name for this
        owner: nothing is changed then

        @throw SANDBOX-REGISTRATION-ERROR code that is restricted or acts for restricted code cannot change the
        registry, which is process-wide (see @ref sandbox_process_wide_registries)
    */
    static bool deregisterChild(string name, string owner) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("deregister a child data provider generator", NOTHING);
        # destroyed after the lock is released, as in registerChild()
        *code previous;
        AutoLock al(dynamic_child_lock);
        if (!exists dynamic_child_owners{name} || dynamic_child_owners{name} != owner) {
            return False;
        }
        previous = remove dynamic_children{name};
        remove dynamic_child_owners{name};
        return True;
    }

    #! Return data provider summary info
    /** Returns summary info for each company, which are the children of the companies provider
    */
    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        # Get summary info for each company from the companies provider
        BcCompaniesDataProvider companies_provider(rest);
        *list<hash<DataProvider::DataProviderSummaryInfo>> rv = companies_provider.getChildProviderSummaryInfo();

        # Add dynamic children if connection is available
        if (conn && dynamic_children) {
            map rv += $1.value($1.key, conn).getSummaryInfo(), dynamic_children.pairIterator();
        }
        return rv;
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        list<string> rv = keys ChildMap;
        if (conn && dynamic_children) {
            rv += keys dynamic_children;
        }
        return rv;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
        if (conn && (*code gen = dynamic_children{name})) {
            return gen(name, conn);
        }
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
