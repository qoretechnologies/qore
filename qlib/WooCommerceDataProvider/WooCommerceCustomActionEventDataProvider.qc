# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceCustomActionEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the WooCommerceDataProvider module
public namespace WooCommerceDataProvider {

#! Base class for WooCommerce custom action event data providers (enrichment needed)
/** Custom action webhooks deliver payloads like \c {"action": "...", "arg": &lt;id&gt;}.
    This class fetches the full resource data from the API using the \c arg value as the resource ID.
*/
public class WooCommerceCustomActionEventDataProvider inherits WooCommerceBaseEventDataProvider {
    #! Creates the object with a REST client
    constructor(WooCommerceRestClient::WooCommerceRestClientIo rest) : WooCommerceBaseEventDataProvider(rest) {
    }

    #! Creates the object with a connection
    constructor(WooCommerceRestClient::WooCommerceRestConnection conn) : WooCommerceBaseEventDataProvider(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : WooCommerceBaseEventDataProvider(options) {
    }

    #! Returns the API resource path for enrichment (e.g., "orders", "products")
    /** Must be overridden by subclasses */
    abstract string getEnrichmentResource();

    #! Returns the API resource path - delegates to getEnrichmentResource()
    string getResourcePath() {
        return getEnrichmentResource();
    }

    #! Handles the content of a delivery whose signature is right: enriches it with the full resource data
    private handleVerifiedEvent(hash<auto> payload) {
        string event_type = getEventType();
        log(LoggerLevel::DEBUG, "handleVerifiedEvent: received %s custom action event", event_type);

        # Custom action payloads: {"action": "...", "arg": <id>}
        auto arg = payload.arg;
        if (!arg || arg == 0 || (arg.typeCode() != NT_INT && arg.typeCode() != NT_STRING)) {
            # only an ID can be read; the argument itself is data of the shop, which the log must not have
            log(LoggerLevel::WARN, "handleVerifiedEvent: cannot enrich %s: the argument has the type %y and no ID",
                event_type, arg.type());
            return;
        }

        # Fetch full resource data
        hash<auto> full_data;
        try {
            # the argument comes from the webhook payload; the REST client sends request paths verbatim
            full_data = doGet(sprintf("%s/%s", getEnrichmentResource(), encode_url(string(arg), True)));
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "handleVerifiedEvent: error enriching %s/%s: %s",
                getEnrichmentResource(), string(arg), http_get_masked_exception_string(ex));
            return;
        }

        notifyObservers(event_type, full_data);
    }
}

} # namespace WooCommerceDataProvider
