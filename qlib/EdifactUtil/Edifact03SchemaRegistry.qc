# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file EdifactSchemaRegistry.qc EDIFACT schema registry

/*  EdifactSchemaRegistry.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! Registry for EDIFACT schemas by release
    public class EdifactSchemaRegistry {
        private:internal {
            # private:internal: the registry is process-wide, so that only this class changes it (qore#8245)
            static hash<string, EdifactSchema> registry = {};
        }

        #! Loads a schema for a release, using cache or a flat-file directory source
        /** @param release the EDIFACT release (ex: "D01B")
            @param opts options:
                - reload: ignore in-memory registry and reload
                - cache_dir: the cache root directory (default: \c QORE_EDIFACT_DIRCACHE or \c ~/.qore/edifact)
                - skip_cache_read: do not read from on-disk cache
                - cache_only: load from cache only
                - cache_error: how to handle cache parse/type errors (ignore, warn, error)
                - cache_warnings: list reference to receive warnings when cache_error is warn
                - dir: directory containing flat files for the release
                - loader_opts: options passed to EdifactDirectoryLoader

            @return the schema; for code that no sandbox governs and whose objects record no restrictions (no parse
            option restricts it or the code that calls it; see @ref Qore::SandboxManager::recordsCreationProvenance()
            "SandboxManager::recordsCreationProvenance()"), the schema that the registry keeps for every caller,
            which is published (registered process-wide and frozen; see
            @ref Qore::SandboxManager::freezePublishedObjects() "SandboxManager::freezePublishedObjects()") before it
            is stored, so that restricted code cannot change, delete, copy or serialize it, and code that a trusted
            (governed) sandbox governs cannot delete it; for other code, a schema of its own, which is not stored

            @throw SANDBOX-REGISTRATION-ERROR the publication of a schema that was loaded for the registry was refused;
            nothing is stored
            @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock of the schema, so that it cannot be published;
            nothing is stored
        */
        public static EdifactSchema loadRelease(string release, *hash<auto> opts) {
            if (!registry) {
                registry = new hash<string, EdifactSchema>();
            }
            bool reload = opts.reload ?? False;
            # the registry and the directory cache are process-wide: sandboxed code neither gets a schema that other
            # code loaded (from a directory that it may not read) nor places one that other code then gets
            # (qore#6750); neither does code whose objects record restrictions: code that a parse option restricts
            # without a sandbox (such as PO_NO_TERMINAL_IO), also when it calls this through a function or a closure of
            # the host, or through an object of the host that it was given; it may change the registry, but a schema
            # that it loads records the restrictions, so that its publication would be refused (qore#8245): the
            # decision is the rule by which a new object records them (SandboxManager::recordsCreationProvenance())
            bool shared = SandboxManager::isProcessWideRegistrationAllowed()
                && !SandboxManager::recordsCreationProvenance();
            if (shared && !reload && registry{release}) {
                return registry{release};
            }

            EdifactDirectoryCache cache(opts.cache_dir);
            *EdifactSchema schema;
            if (!opts.skip_cache_read) {
                hash cache_opts = {
                    "cache_error": opts.cache_error ?? "warn",
                    "cache_warnings": opts.cache_warnings,
                };
                schema = cache.loadSchema(release, cache_opts);
                if (schema) {
                    if (shared) {
                        EdifactSchemaRegistry::publish(schema);
                        registry{release} = schema;
                    }
                    return schema;
                }
            }

            if (opts.cache_only) {
                throw "EDIFACT-CACHE-MISS", sprintf("no cached schema for release %y", release);
            }

            if (!opts.dir) {
                throw "EDIFACT-DIR-ERROR", sprintf("no directory provided for release %y", release);
            }

            EdifactDirectoryLoader loader();
            schema = loader.loadFromFlatDir(opts.dir, release, opts.loader_opts ?? {});
            if (shared) {
                # checked before it is cached or stored: a refused schema is neither (qore#8992)
                EdifactSchemaRegistry::publish(schema);
                cache.writeSchema(schema);
                registry{release} = schema;
            }
            return schema;
        }

        #! Publishes a schema that the registry keeps for every caller before it is stored (issues #7685, #8245)
        /** getRelease() and loadRelease() return the schemas of the registry to every caller, so a schema is published
            to every %Program (see @ref Qore::SandboxManager::freezePublishedObjects()
            "SandboxManager::freezePublishedObjects()"): it is registered process-wide and frozen, so that restricted
            code cannot change, delete, copy or serialize it, and code that a trusted (governed) sandbox governs cannot
            delete it.  Only code that no sandbox governs and whose objects record no restrictions (see
            @ref Qore::SandboxManager::recordsCreationProvenance() "SandboxManager::recordsCreationProvenance()")
            stores a schema in the registry, and the schema that it stores is one that it built itself.  Every other
            object that a published schema reaches must be frozen already, as every caller would share it (see
            @ref Qore::SandboxManager::checkPublishedObjects() "SandboxManager::checkPublishedObjects()"; qore#8992)

            @throw SANDBOX-REGISTRATION-ERROR the publication was refused, or the schema reaches an object that is not
            frozen
            @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock of the schema
        */
        private:internal static publish(EdifactSchema schema) {
            SandboxManager::freezePublishedObjects(schema, ("EdifactUtil::EdifactSchema",));
            if (SandboxManager::isSharedObject(schema)) {
                # every object that the schema holds must be frozen already: every caller would share it; a
                # schema that holds another object is refused, and not stored (qore#8992)
                SandboxManager::checkPublishedObjects(schema);
            }
        }

        # process-wide registry getter (qore#8245)
        #! Returns the schema for a release if loaded
        /** The schema is published to every caller (see loadRelease()): restricted code cannot change, delete, copy or
            serialize it, and code that a trusted (governed) sandbox governs cannot delete it
        */
        public static *EdifactSchema getRelease(string release) {
            if (!registry) {
                return NOTHING;
            }
            return registry{release};
        }

        #! Returns a list of loaded releases
        public static list<string> listReleases() {
            if (!registry) {
                return ();
            }
            return keys registry;
        }
    }
}
