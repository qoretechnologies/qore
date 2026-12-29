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

        *int id = getRecordId(payload);
        if (!id) {
            return;
        }

        # Fetch full resource data
        hash<auto> full_data;
        try {
            full_data = doGet(sprintf("%s/%d", getEnrichmentResource(), id));
        } catch (hash<ExceptionInfo> ex) {
            # an answer that is too large for the memory limit is so each time, so that is an error of the record
            if (DataProvider::WebhookDelivery::isStop(ex) && ex.err != "SANDBOX-MEMORY-LIMIT") {
                rethrow;
            }
            # no error for the service: it does not send the delivery again, and it can turn off a webhook whose
            # deliveries fail
            log(LoggerLevel::ERROR, "handleVerifiedEvent: error enriching %s/%d: %s",
                getEnrichmentResource(), id, http_get_masked_exception_string(ex));
            return;
        }

        notifyObservers(event_type, full_data);
    }

    #! Returns the ID of the record of a delivery, or @ref nothing if the argument of the action is no ID
    private *int getRecordId(hash<auto> payload) {
        # Custom action payloads: {"action": "...", "arg": <id>}
        auto arg = payload.arg;
        # only a number can be the ID of a resource; the argument itself is data of the shop, which must not be in the
        # log
        int id = arg.typeCode() == NT_INT || (arg.typeCode() == NT_STRING && regex(arg, "^[0-9]{1,18}\\z"))
            ? arg.toInt()
            : 0;
        if (id > 0) {
            return id;
        }
        log(LoggerLevel::WARN, "getRecordId: cannot enrich %s: the argument has the type %y and no ID", getEventType(),
            arg.type());
    }

    #! Returns the parts of the callback for an infrastructure with a queue for deliveries
    /** The record is read before the event is raised.
    */
    private hash<auto> getDeliveryQueue(string secret) {
        return WooCommerceBaseEventDataProvider::getDeliveryQueue(secret) + {
            "read": hash<auto> sub (auto request) { return readDelivery(request); },
            "process": sub (auto request, hash<auto> record) {
                if (record) {
                    notifyObservers(getEventType(), record);
                }
            },
        };
    }

    #! Reads the record of a delivery from the queue of the infrastructure
    /** This makes one request that reads, starts no thread and raises no event, so it can be called again.

        @param request a delivery that was accepted

        @return the record, or an empty hash if the delivery has no event

        @throw WEBHOOK-READ-RETRY the record could not be read, but can be there later
        @throw WEBHOOK-READ-ERROR the record cannot be read
    */
    private hash<auto> readDelivery(auto request) {
        *hash<auto> payload = getAcceptedPayload(request);
        *int id = payload ? getRecordId(payload) : NOTHING;
        if (!id) {
            return {};
        }
        string path = sprintf("%s/%d", getEnrichmentResource(), id);
        DataProvider::WebhookReadLimit limit();
        *int status;
        try {
            hash<auto> response = rest.restDoRequestWithOptions("GET", path, NOTHING, NOTHING, {
                # the client would raise an error that is in the body of the answer, without the status
                "error_passthru": True,
                "allow_any_response": True,
            } + limit.getRequestOptions());
            status = response.status_code;
            if (status < 300 && response.body.typeCode() == NT_HASH && response.body) {
                return response.body;
            }
            throw "WOOCOMMERCE-WEBHOOK-ERROR", "the answer is no record", {
                "status_code": status,
                "headers": response.headers,
            };
        } catch (hash<ExceptionInfo> ex) {
            DataProvider::WebhookDelivery::throwReadError(ex, sprintf("%s of a delivery could not be read from the "
                "WooCommerce API: %s", path, exists status ? sprintf("the answer has the HTTP status %d%s", status,
                    status < 300 ? " and no record" : "") : log_get_masked_exception_code(ex)),
                exists status ? ex.arg.headers : NOTHING);
        }
    }
}

} # namespace WooCommerceDataProvider
