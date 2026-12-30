# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationBaseEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShipStationDataProvider module
public namespace ShipStationDataProvider {

#! What was read of a delivery, for the next try to read it
/** The infrastructure processes the deliveries of a webhook one after the other, so there is one at most
*/
class ShipStationKeptPages {
    private:internal {
        #! the delivery, when it was kept, and what was read of it
        *hash<auto> kept;
    }

    #! Keeps what was read of the list at \a path, in place of any other
    synchronized keep(string path, hash<auto> data) {
        kept = {"path": path, "time": clock_get_monotonic_us(), "data": data};
    }

    #! Returns what was read of the list at \a path within the given number of microseconds; nothing is kept then
    synchronized *hash<auto> take(string path, int max_age) {
        *hash<auto> rv = remove kept;
        return rv && rv.path == path && clock_get_monotonic_us() - rv.time < max_age ? rv.data : NOTHING;
    }

    #! Keeps nothing any more
    synchronized clear() {
        remove kept;
    }
}

#! Base class for ShipStation event data providers
/** This abstract class provides common functionality for all ShipStation webhook-based event providers.

    ShipStation webhooks are registered via POST /webhooks/subscribe and deliver events via HTTP POST.
    A delivery has no data: it names the orders or shipments of the event with a \c resource_url, and the trigger reads
    them from there with the login of the connection.

    ShipStation does not sign its deliveries, so a delivery cannot be verified; the address of the webhook is random and
    new at each start.  The trigger therefore takes nothing but the \c resource_url from a delivery, and only if it is
    a list of the orders (or, for a shipment event, of the shipments) of ShipStation's own API; it always sends the
    request to the server of the connection and takes no answer from another one.  Any other delivery is dropped and
    logged without its content.

    A delivery can stand for many orders or shipments, for example after an import: there is one event for each of
    them, in the order of the list, for all pages of the list up to a limit of 5,000 orders or shipments and 40
    pages; what is not read is logged as an error.

    The events are raised one after the other in the thread of the delivery, and ShipStation gets its answer when all
    of them have been processed, so it can stop waiting for the answer to a large import although there is no error.
    Reading a page can wait up to 75 seconds if ShipStation's limit for requests is reached.
    An infrastructure with a queue for deliveries answers ShipStation at once and reads the pages later.  A try to read
    them has 60 seconds; the next one goes on with the page that is missing, and then reads the list once more, as it
    can have changed meanwhile.  What was read is kept for one hour in the trigger: after a longer wait, or after a new
    start, the list is read from its first page.  An order or shipment without an ID that came to an earlier page in
    the meantime is not read, as nothing tells it from those that are there already.  A delivery that fails in the end
    can be processed again there.
    ShipStation gets an error only if no event of the delivery could be processed; an event that fails among others is
    logged and not sent again, as ShipStation could only repeat the whole delivery with the events that were processed.
*/
public class ShipStationBaseEventDataProvider inherits ShipStationDataProviderBase, DataProvider::DelayedObservable {
    public {
        #! Local options (event-specific options)
        const LocalOptions = {
            "store_id": <DataProviderOptionInfo>{
                "display_name": "Store ID",
                "short_desc": "The store to watch for events",
                "type": AbstractDataProviderTypeMap."*int",
                "desc": "The ShipStation store ID to monitor for events. If not specified, watches all stores.",
                "ref_data": "stores",
            },
        };
    }

    private {
        #! The servers of ShipStation's API, which can be numbered
        const ApiOriginRegex = "^https://ssapi[0-9]{0,4}\\.shipstation\\.com\\z";

        #! A query with the characters that a URL can have there
        const QueryRegex = "^[A-Za-z0-9._~!$&'()*+,;=:@/?%-]*\\z";

        #! The number of orders or shipments that are read with one request: the most that ShipStation allows
        const PageSize = 500;

        #! The most pages that are read for one delivery: the requests that ShipStation allows in one minute
        const MaxPages = 40;

        #! The most orders or shipments of one delivery that have an event
        /** The address in a delivery can be any list of the account
        */
        const MaxRecords = 5000;

        #! The most errors of observers that the exception for a delivery has, and the most entries named in the log
        const MaxErrors = 10;

        #! Store ID to filter events (optional)
        *int store_id;

        #! The most tries in a row to read a delivery whose time ends without another page
        const MaxTimeouts = 5;

        #! The time in microseconds for which the next try can use the pages of a delivery
        const KeepTime = 3600000000;

        #! What was read of a delivery whose other pages could not be read yet
        ShipStationKeptPages kept_pages();

        #! The webhook, and if the trigger is started
        DataProvider::WebhookTriggerState state();
    }

    #! Creates the object with a REST client
    constructor(ShipStationRestClient::ShipStationRestClientIo rest, *hash<auto> options)
            : ShipStationDataProviderBase(rest) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions, options);
        if (copts.store_id) {
            store_id = copts.store_id.value ?? copts.store_id;
        }
    }

    #! Stops observing and deletes the object
    destructor() {
        # it cannot be started again while the webhook is deleted
        stopEventsIntern(True);
    }

    #! Returns the event type that this provider handles
    /** Must be overridden by subclasses */
    abstract string getEventType();

    #! Returns the ShipStation webhook event type (e.g., ORDER_NOTIFY)
    /** Must be overridden by subclasses */
    abstract string getWebhookEventType();

    #! Returns the event data type
    /** Must be overridden by subclasses */
    abstract AbstractDataProviderType getEventDataType();

    #! Called when all observers have been added to the object
    observersReady() {
        # the trigger can be deleted while it starts, which stops it; its members are gone then
        DataProvider::WebhookTriggerState started = state;
        string trigger_name = self.className();
        *LoggerInterface webhook_logger = getLogger();
        *int start = started.start();
        if (!exists start) {
            # another webhook would replace the first one, which nothing would delete
            return;
        }
        try {
            startWebhook(started, start, trigger_name, webhook_logger);
        } catch (hash<ExceptionInfo> ex) {
            if (*hash<auto> webhook_info = started.fail(start)) {
                started.deleteWebhook(webhook_info, webhook_logger, trigger_name);
            }
            rethrow;
        }
    }

    #! Makes the webhook of the trigger and registers it with the service
    /** @param started the state of the trigger, which is still there if the trigger is deleted meanwhile
        @param start the number of the start
        @param trigger_name the name of the trigger for the log
        @param webhook_logger the logger of the trigger
    */
    private startWebhook(DataProvider::WebhookTriggerState started, int start, string trigger_name,
            *LoggerInterface webhook_logger) {
        # Get store_id from context if not provided
        if (!exists store_id) {
            *hash<auto> ctx = DataProvider::DataProviderDataContextHelper::getHash();
            if (ctx.store_id) {
                store_id = ctx.store_id;
            }
        }

        # this is still there if the trigger is deleted meanwhile
        ShipStationWebhooks webhooks(rest, webhook_logger);
        # what the error of a registration must not have
        list<auto> hidden = DataProvider::WebhookDelivery::getClientCredentials(rest);

        # Create local webhook endpoint
        hash<auto> webhook_info = DataProvider::DataProviderWebhook::createWebhook({
            "method": "POST",
            # a delivery to the webhook of an earlier start has no event
            "callback": auto sub (auto payload) { handleWebhookEvent(payload, start); },
            # for an infrastructure that answers the service at once; a delivery that waits belongs to the next start of
            # the trigger, too, so only "accept" looks at the start
            "delivery_queue": {
                "accept": *string sub (auto payload) {
                    return started.isCurrent(start) ? checkDelivery(payload) : "the trigger was stopped";
                },
                "read": auto sub (auto payload) { return readDelivery(payload); },
                "process": sub (auto payload, auto data) { processDelivery(payload, data); },
            },
        });
        # a delivery can come before the answer to the registration
        if (!started.setWebhook(start, webhook_info)) {
            started.deleteWebhook(webhook_info, webhook_logger, trigger_name);
            return;
        }

        # Register webhook with ShipStation
        string webhook_id;
        try {
            hash<auto!> body = {
                "target_url": webhook_info.url,
                "event": getWebhookEventType(),
                "friendly_name": sprintf("Qore %s webhook", getEventType()),
            };

            # Optionally filter by store
            if (store_id) {
                body.store_id = store_id;
            }

            webhook_id = webhooks.registerWebhook(body);
        } catch (hash<ExceptionInfo> ex) {
            DataProvider::WebhookDelivery::rethrowRegistrationError(ex, hidden + webhook_info.url, started.fail(start),
                True, started);
        }

        if (!started.setRegistration(start, webhook_id)) {
            # stopped while the webhook was registered, so the stop did not know of it
            started.unregisterWebhook(\webhooks.deleteWebhook(), webhook_id, webhook_logger, trigger_name);
        }
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        string event_type = getEventType();
        return {
            event_type: <DataProviderMessageInfo>{
                "desc": sprintf("A %s event has occurred", event_type),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example data for the given observable event
    private auto getExampleEventDataImpl(string event_id) {
        return getExampleEventData();
    }

    #! Returns example event data - to be overridden by subclasses
    private hash<auto> getExampleEventData() {
        return {
            "event": getEventType(),
            "resource_url": "https://ssapi.shipstation.com/orders?orderNumber=TEST-001",
            "resource_type": getWebhookEventType(),
        };
    }

    #! Stops the webhook and cleans up
    /** @param last if @ref True, the trigger cannot be started again
    */
    private stopEventsIntern(bool last = False) {
        # another thread can delete the trigger at any time, so all that is needed is read first; nothing that can fail
        # comes before the stop, which deletes the webhook of the infrastructure also if the client is gone
        DataProvider::WebhookTriggerState stopping = state;
        ShipStationKeptPages pages = kept_pages;
        auto client = rest;
        string trigger_name = self.className();
        *LoggerInterface webhook_logger = getLogger();
        on_exit pages.clear();
        stopping.stopWebhook(sub (string id) {
            new ShipStationWebhooks(client, webhook_logger).deleteWebhook(id);
        }, last, webhook_logger, trigger_name);
    }

    #! Handle incoming webhook events from ShipStation
    /** @param payload the body of the delivery
        @param start the number of the start that made the webhook
    */
    private handleWebhookEvent(auto payload, int start) {
        string event_type = getEventType();
        if (!state.isCurrent(start)) {
            log(LoggerLevel::INFO, "handleWebhookEvent: dropping a delivery for %s events: the trigger was stopped",
                event_type);
            return;
        }
        *string refusal;
        *string path = getDeliveryPath(payload, \refusal);
        if (refusal) {
            log(LoggerLevel::ERROR, "handleWebhookEvent: dropping a delivery for %s events: %s", event_type, refusal);
            return;
        }
        if (!path) {
            return;
        }

        # all pages are read before the first event: if a page cannot be read for a moment, there is no event, and
        # ShipStation can send the whole delivery again
        *list<auto> records = readRecords(path, start);
        if (exists records) {
            processRecords(payload, records, start);
        }
    }

    #! Returns the path and the query of the resource of a delivery
    /** ShipStation sends this:
        @code{.json}
{
    "resource_url": "https://ssapi.shipstation.com/...",
    "resource_type": "ORDER_NOTIFY|ITEM_ORDER_NOTIFY|SHIP_NOTIFY|ITEM_SHIP_NOTIFY"
}
        @endcode

        @param payload the body of the delivery
        @param refusal the reason, if the delivery is dropped as it is not one of ShipStation's

        @return the path from getResourcePath(), or @ref nothing if the delivery has no event: it is dropped, or it is
        for another type of event
    */
    private *string getDeliveryPath(auto payload, reference<*string> refusal) {
        if (payload.typeCode() != NT_HASH) {
            refusal = "it is not a JSON object";
            return;
        }
        log(LoggerLevel::DEBUG, "getDeliveryPath: received %s event", getEventType());
        auto received_type = payload.resource_type;
        if (received_type.val() && received_type !== getWebhookEventType()) {
            log(LoggerLevel::DEBUG, "getDeliveryPath: ignoring another event type (expecting %s)",
                getWebhookEventType());
            return;
        }
        *string path = getResourcePath(payload.resource_url);
        if (!path) {
            refusal = sprintf("its \"resource_url\" is not a list of %s of the ShipStation API", getResourceName());
        }
        return path;
    }

    #! Checks a delivery before it is stored in the queue of the infrastructure
    /** @param payload the body of the delivery

        @return the reason if it is refused
    */
    private *string checkDelivery(auto payload) {
        *string refusal;
        getDeliveryPath(payload, \refusal);
        return refusal;
    }

    #! Reads the orders or shipments of a delivery from the queue of the infrastructure
    /** This makes only requests that read, starts no thread and raises no event, so it can be called again; it goes on
        with the first page that is missing then.

        @param payload the body of a delivery that checkDelivery() accepted

        @return the orders or shipments, which can be none

        @throw WEBHOOK-READ-RETRY a page could not be read, but can be there later
        @throw WEBHOOK-READ-ERROR a page cannot be read, or the time of several tries in a row ended without it
    */
    private list<auto> readDelivery(auto payload) {
        *string refusal;
        *string path = getDeliveryPath(payload, \refusal);
        if (refusal) {
            # such as after the address of the connection was changed
            throw "WEBHOOK-READ-ERROR", sprintf("a delivery for %s events cannot be processed: %s", getEventType(),
                refusal);
        }
        return path ? readRecords(path, NOTHING, getReadLimit()) ?? () : ();
    }

    #! Returns the time for one try to read a delivery from the queue of the infrastructure
    private DataProvider::WebhookReadLimit getReadLimit() {
        return new DataProvider::WebhookReadLimit();
    }

    #! Raises the events of a delivery from the queue of the infrastructure
    /** @param payload the body of the delivery
        @param records what readDelivery() returned
    */
    private processDelivery(auto payload, auto records) {
        processRecords(payload, records);
    }

    #! Raises one event for each order or shipment of a delivery
    /** @param payload the body of the delivery
        @param records the orders or shipments
        @param start the number of the start of the trigger when the delivery came; without it, the delivery is from the
        queue of the infrastructure

        @throw OBSERVER-NOTIFICATION-ERROR no event could be processed, or, for a delivery from the queue, at least one
    */
    private processRecords(hash<auto> payload, list<auto> records, *int start) {
        string event_type = getEventType();
        string resource = getResourceName();
        # one event for each order or shipment
        int other_store = 0;
        int processed = 0;
        int failed = 0;
        # the first errors of events that could not be processed, and the orders or shipments that they are for
        list<hash<ExceptionInfo>> errors();
        list<string> failed_ids();
        foreach hash<auto> record in (records) {
            if (exists start && !state.isCurrent(start)) {
                log(LoggerLevel::WARN, "handleWebhookEvent: the trigger was stopped during a delivery; the last %d of "
                    "the %d %s have no %s event", records.size() - $#, records.size(), resource, event_type);
                break;
            }
            if (!isEventStore(record)) {
                ++other_store;
                continue;
            }
            try {
                notifyObservers(event_type, {
                    "event": event_type,
                    "resource_url": payload.resource_url,
                    "resource_type": getWebhookEventType(),
                } + getEventSpecificFields(record));
                ++processed;
            } catch (hash<ExceptionInfo> ex) {
                # no other event after an observer whose thread or Program is stopped; a limit can be that of the
                # observer's own sandbox: the others get the next events then, and if it is the limit of this code, the
                # loop does not go on
                if (ex.err != "OBSERVER-NOTIFICATION-ERROR"
                    || (ex.arg.typeCode() == NT_LIST
                        && (select ex.arg, $1.err == "THREAD-CANCELLED" || $1.err == "PROGRAM-INTERRUPTED"))) {
                    rethrow;
                }
                # an event that cannot be processed does not stop the others
                if (++failed <= MaxErrors) {
                    push errors, ex;
                    push failed_ids, getRecordId(record);
                }
            }
        }
        if (other_store) {
            log(LoggerLevel::ERROR, "handleWebhookEvent: dropping %d of the %d %s of a delivery for %s events: they "
                "are not of the store of the trigger", other_store, records.size(), resource, event_type);
        }
        if (failed && processed && exists start) {
            # an error would make ShipStation send the delivery again, with the events that were processed
            log(LoggerLevel::ERROR, "handleWebhookEvent: %d of the %d %s of a delivery had a %s event that could not "
                "be processed; they are not sent again: %s %s%s; the first error: %s", failed, records.size(), resource,
                event_type, getIdKey(), failed_ids.join(", "),
                failed > MaxErrors ? sprintf(" and %d more", failed - MaxErrors) : "",
                log_get_masked_exception_code(getObserverError(errors[0])));
        } else if (failed && exists start) {
            throw "OBSERVER-NOTIFICATION-ERROR", sprintf("%d of the %d %s of a delivery had an event that could not be "
                "processed; the first error: %s", failed, records.size(), resource, errors[0].desc), errors;
        } else if (failed) {
            # a delivery from the queue is not sent again by itself: a person decides if it is processed again; the
            # texts of the observers, which can have data of the event, are not in the error
            throw "OBSERVER-NOTIFICATION-ERROR", sprintf("%d of the %d %s of a delivery had an event that could not be "
                "processed: %s %s%s;%s the first error: %s", failed, records.size(), resource, getIdKey(),
                failed_ids.join(", "), failed > MaxErrors ? sprintf(" and %d more", failed - MaxErrors) : "",
                # those are processed twice if the delivery is processed again
                processed ? sprintf(" the events of %d others were processed;", processed) : "",
                log_get_masked_exception_code(getObserverError(errors[0])));
        }
    }

    #! Returns the error of the first observer in the error of an event
    private static auto getObserverError(hash<ExceptionInfo> ex) {
        return ex.arg.typeCode() == NT_LIST && ex.arg ? ex.arg[0] : ex;
    }

    #! Reads all orders or shipments of a delivery
    /** @param path the path and the query, from getResourcePath()
        @param start the number of the start of the trigger when the delivery came
        @param limit the time for all pages, for a delivery from the queue of the infrastructure: no request is made
        again here then, and each page that cannot be read is an error

        @return the orders or shipments, each one once, or @ref nothing if the trigger was stopped meanwhile; what is
        missing is in the log

        @throw SHIPSTATION-WEBHOOK-ERROR a page could not be read, but can be there later
        @throw WEBHOOK-READ-RETRY the same with \a limit
        @throw WEBHOOK-READ-ERROR with \a limit: a page cannot be read
    */
    private *list<auto> readRecords(string path, *int start, *DataProvider::WebhookReadLimit limit) {
        string event_type = getEventType();
        string resource = getResourceName();
        string id_key = getIdKey();
        # what an earlier try read
        *hash<auto> kept = limit ? kept_pages.take(path, getKeepTime()) : NOTHING;
        # with the entries that are ignored
        int count = kept.count ?? 0;
        # the number that ShipStation has for the list
        int total = kept.total ?? 0;
        # the entries whose dates cannot be read on this host
        int unread = kept.unread ?? 0;
        # the entries with a text that is no date
        int invalid = kept.invalid ?? 0;
        list<auto> records = kept.records ?? ();
        # a list that changes while it is read can have an order or shipment twice
        hash<string, bool> seen = kept.seen ?? {};
        int first = kept.page ?? 1;
        # True if the list is read once more from its first page: it can have changed since an earlier try, and an entry
        # can have moved to a page that was read before.  The number of entries does not tell that, as one can have
        # gone and another one come
        bool again = kept.again ?? False;
        # True if this try read a page
        bool arrived = False;
        # the tries in a row whose time ended without another page
        int timeouts = kept.timeouts ?? 0;
        # no copy here: the list grows with each page
        remove kept;
        for (int page = first;; ++page) {
            hash<auto> reply;
            try {
                reply = limit
                    ? DataProvider::DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
                        return fetchPage(path, page, limit.getRequestOptions());
                    })
                    : fetchPage(path, page);
            } catch (hash<ExceptionInfo> ex) {
                # an answer that is too large for the memory limit is so each time: without a queue, that is an error
                # of the page, as ShipStation would only send the delivery again
                if (DataProvider::WebhookDelivery::isStop(ex) && (limit || ex.err != "SANDBOX-MEMORY-LIMIT")) {
                    rethrow;
                }
                if (limit) {
                    timeouts = arrived ? 0 : timeouts;
                    if (limit.isOver() && !arrived && ++timeouts >= MaxTimeouts) {
                        throw "WEBHOOK-READ-ERROR", sprintf("page %d of the %s of a delivery did not arrive in the "
                            "time to read it, %d times in a row", page, resource, timeouts);
                    }
                    try {
                        DataProvider::WebhookDelivery::throwReadError(ex, sprintf("page %d of the %s of a delivery "
                            "could not be read from the ShipStation API%s: %s", page, resource,
                            # only the check for changes is missing then
                            again ? " when the list was read once more to find changes" : "", getFetchError(ex)),
                            getRetryHeaders(ex.arg));
                    } catch (hash<ExceptionInfo> error) {
                        if (error.err == "WEBHOOK-READ-RETRY") {
                            kept_pages.keep(path, {
                                "page": page,
                                "count": count,
                                "total": total,
                                "unread": unread,
                                "invalid": invalid,
                                "records": records,
                                "seen": seen,
                                "timeouts": timeouts,
                                "again": again,
                            });
                        } else if (first > 1 && !again && page == first && ex.err == "SHIPSTATION-WEBHOOK-ERROR") {
                            # the list can have become shorter, so that it does not have the page any more
                            again = True;
                            total = 0;
                            page = 0;
                            continue;
                        }
                        rethrow;
                    }
                }
                bool temporary = DataProvider::WebhookDelivery::isTemporaryError(ex);
                log(LoggerLevel::ERROR, "readRecords: error fetching page %d of the %s of a delivery: %s; the %s %s "
                    "have no %s event", page, resource, getFetchError(ex), resource,
                    temporary ? "of the delivery" : "from this page on", event_type);
                if (temporary) {
                    throw "SHIPSTATION-WEBHOOK-ERROR", sprintf("the %s of a delivery could not be read from the "
                        "ShipStation API", resource);
                }
                break;
            }
            if (exists start && !state.isCurrent(start)) {
                log(LoggerLevel::WARN, "readRecords: the trigger was stopped while the %s of a delivery were read; "
                    "they have no %s event", resource, event_type);
                return;
            }
            arrived = True;
            *list<auto> page_records = reply{resource};
            int size = page_records.size();
            if (reply.total.typeCode() == NT_INT) {
                total = max(total, reply.total);
            }
            foreach auto record in (page_records) {
                if (record.typeCode() != NT_HASH) {
                    if (again) {
                        continue;
                    }
                    ++count;
                    log(LoggerLevel::ERROR, "readRecords: page %d of the %s of a delivery has an entry of type %y, "
                        "which is ignored", page, resource, record.type());
                    continue;
                }
                auto id = record{id_key};
                if (id.typeCode() == NT_INT || id.typeCode() == NT_STRING) {
                    if (seen{id}) {
                        continue;
                    }
                    seen{id} = True;
                } else if (again) {
                    # nothing tells if it is there already
                    continue;
                }
                ++count;
                try {
                    # one by one, as a date that cannot be read is no reason to drop the others
                    records += ShipStationDateType::convertReply(record);
                } catch (hash<ExceptionInfo> ex) {
                    if (DataProvider::WebhookDelivery::isStop(ex)) {
                        rethrow;
                    }
                    if (ex.err != "TYPE-VALUE-ERROR") {
                        # such as TZINFO-ERROR, if the host has no data for ShipStation's time zone
                        if (++unread == 1) {
                            log(LoggerLevel::ERROR, "readRecords: the dates of the %s of a delivery cannot be read on "
                                "this host: %s; the %s with such dates have no %s event", resource,
                                log_get_masked_exception_summary(ex), resource, event_type);
                        }
                        continue;
                    }
                    if (++invalid > MaxErrors) {
                        continue;
                    }
                    # the error starts with the name of the field, which is one of those known here
                    log(LoggerLevel::ERROR, "readRecords: page %d of the %s of a delivery has an entry (%s %s) whose "
                        "field %s is no date; it has no %s event", page, resource, id_key,
                        getRecordId(record),
                        (log_get_masked_exception_desc(ex) =~ x/^field "(\w+)"/)[0] ?? "?", event_type);
                }
            }

            # without the number of pages, a full page can have another one after it
            if (!size || (reply.pages.typeCode() == NT_INT ? page >= reply.pages : size < PageSize)) {
                if (first > 1 && !again) {
                    # the entries that are there already are not taken twice
                    again = True;
                    total = 0;
                    page = 0;
                    continue;
                }
                if (total > count) {
                    log(LoggerLevel::ERROR, "readRecords: ShipStation gave only %d of the %d %s of a delivery; the "
                        "others have no %s event", count, total, resource, event_type);
                } else if (!count) {
                    log(LoggerLevel::WARN, "readRecords: dropping a delivery for %s events: ShipStation has no %s for "
                        "it", event_type, resource);
                }
                break;
            }
            if (page == MaxPages || records.size() >= MaxRecords) {
                # without the number of pages, the limit can be the end of the list; if the list is read once more, all
                # entries can be there already
                if ((again || reply.pages.typeCode() != NT_INT) && total && count >= total) {
                    break;
                }
                log(LoggerLevel::ERROR, "readRecords: a delivery has more than %d pages or %d %s; those after page %d "
                    "have no %s event", MaxPages, MaxRecords, resource, page, event_type);
                break;
            }
        }
        if (invalid > MaxErrors) {
            log(LoggerLevel::ERROR, "readRecords: %d of the %s of a delivery have a field that is no date; only the "
                "first %d are named here; they have no %s event", invalid, resource, MaxErrors, event_type);
        }
        if (records.size() > MaxRecords) {
            log(LoggerLevel::ERROR, "readRecords: a delivery has %d %s; those after the first %d have no %s event",
                records.size(), resource, MaxRecords, event_type);
            splice records, MaxRecords;
        }
        return records;
    }

    #! Returns the time in microseconds for which the next try can use the pages of a delivery
    private int getKeepTime() {
        return KeepTime;
    }

    #! Returns the header of an answer that says when a request can be made again
    /** @param arg the argument of the exception of fetchPage()
    */
    private static *hash<auto> getRetryHeaders(auto arg) {
        if (arg.typeCode() == NT_HASH && arg.hasKey("headers") && arg.headers.typeCode() == NT_HASH) {
            # ShipStation has a header of its own for the seconds
            auto value = arg.headers."retry-after" ?? arg.headers."x-rate-limit-reset";
            return exists value ? {"retry-after": value} : NOTHING;
        }
    }

    #! Returns the error of a request for a page without anything of the delivery or of the answer
    private string getFetchError(hash<ExceptionInfo> ex) {
        return ex.err == "SHIPSTATION-WEBHOOK-ERROR" ? log_get_masked_exception_desc(ex)
            : log_get_masked_exception_code(ex);
    }

    #! Returns @ref True if an order or shipment can be of the store of the trigger
    /** The store in the address of a delivery can be any store of the account.  ShipStation does not say when a record
        has no store, so such a record is used.
    */
    private bool isEventStore(hash<auto> record) {
        auto event_store = record.advancedOptions.storeId ?? record.storeId;
        return !store_id || !exists event_store || event_store == store_id;
    }

    #! Returns the name of the ID of an order or shipment
    private string getIdKey() {
        return getResourceName() == "orders" ? "orderId" : "shipmentId";
    }

    #! Returns the ID of an order or shipment for the log
    /** A text there can be anything, so only a number is used
    */
    private string getRecordId(hash<auto> record) {
        auto id = record{getIdKey()};
        return id.typeCode() == NT_INT ? id.toString() : "unknown";
    }

    #! Returns the name of the list in the API that has the data of the events: \c "orders" or \c "shipments"
    private string getResourceName() {
        return getWebhookEventType() =~ /SHIP/ ? "shipments" : "orders";
    }

    #! Returns the path and the query of the resource of a delivery
    /** @param resource_url the \c resource_url of the delivery, which can come from anybody who knows the address of
        the webhook

        @return the path with the query, or @ref nothing if it is not a list of the trigger's resource on a server of
        ShipStation's API or on the server of the connection
    */
    private *string getResourcePath(auto resource_url) {
        if (resource_url.typeCode() != NT_STRING) {
            return;
        }
        string resource = "/" + getResourceName();
        *string query;
        int pos = resource_url.find("?");
        string address = pos == -1 ? resource_url : resource_url.substr(0, pos);
        if (pos != -1) {
            query = resource_url.substr(pos);
            if (!regex(query, QueryRegex)) {
                return;
            }
            try {
                # the names of the parameters are decoded later
                if (!decode_url(query).val()) {
                    return;
                }
            } catch (hash<ExceptionInfo> ex) {
                if (DataProvider::WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
                return;
            }
        }
        if (address.size() <= resource.size() || address.substr(-resource.size()) != resource) {
            return;
        }
        string origin = address.substr(0, address.size() - resource.size());
        if (!regex(origin, ApiOriginRegex) && origin != regex_subst(rest.getUrl(), "/+\\z", "")) {
            return;
        }
        return resource + query;
    }

    #! Returns the path and the query of one page of the resource
    /** @param path the path and the query, from getResourcePath(); a page and a page size there are replaced
        @param page the number of the page, from 1
    */
    private string getPagePath(string path, int page) {
        int pos = path.find("?");
        list<string> params = pos == -1 ? new list<string>() : path.substr(pos + 1).split("&");
        params = select params, $1.val() && decode_url($1.split("=")[0]).lwr() !~ /^page(size)?$/;
        push params, sprintf("page=%d", page);
        push params, sprintf("pageSize=%d", PageSize);
        return (pos == -1 ? path : path.substr(0, pos)) + "?" + (foldl $1 + "&" + $2, params);
    }

    #! Returns one page of the orders or shipments of a delivery
    /** @param path the path and the query, from getResourcePath()
        @param page the number of the page, from 1
        @param limits options for the request, from WebhookReadLimit::getRequestOptions()

        @return the answer, with the list of orders or shipments

        @throw SHIPSTATION-WEBHOOK-ERROR the server of the connection sent the request on to another address, or gave an
        error (the argument has the \c status_code and the \c headers then), another page or no list
    */
    private hash<auto> fetchPage(string path, int page, *hash<auto> limits) {
        log(LoggerLevel::DEBUG, "fetchPage: fetching page %d of the %s of a delivery", page, getResourceName());
        hash<auto> response = rest.restDoRequestWithOptions("GET", getPagePath(path, page), NOTHING, NOTHING, {
            # no other place can give the data of an event: the client does not follow a redirect
            "redirect_passthru": True,
            # the client would raise an error that is in the body of the answer, without the status
            "error_passthru": True,
            "allow_any_response": True,
        } + limits);
        int status = response.status_code;
        if (status >= 300 && status < 400) {
            # without the address
            throw "SHIPSTATION-WEBHOOK-ERROR", "the request was redirected; redirects are not followed here";
        }
        if (status >= 400) {
            throw "SHIPSTATION-WEBHOOK-ERROR", sprintf("the answer has the HTTP status %d", status),
                {"status_code": status, "headers": response.headers};
        }
        # the dates are texts here
        auto reply = response.body;
        if (reply.typeCode() != NT_HASH) {
            throw "SHIPSTATION-WEBHOOK-ERROR", sprintf("the answer is not a JSON object (type %y)", reply.type());
        }
        if (reply{getResourceName()}.typeCode() != NT_LIST && (exists reply{getResourceName()} || reply.total !== 0)) {
            throw "SHIPSTATION-WEBHOOK-ERROR", sprintf("the answer has no list of %s", getResourceName());
        }
        if (reply.page.typeCode() == NT_INT && reply.page != page && reply{getResourceName()}) {
            throw "SHIPSTATION-WEBHOOK-ERROR", sprintf("page %d was asked for, but the answer is page %d", page,
                reply.page);
        }
        return reply;
    }

    #! Returns event-specific fields from the fetched data
    /** Can be overridden by subclasses to extract additional fields */
    private hash<auto> getEventSpecificFields(hash<auto> event_data) {
        return {};
    }

    #! Tries to fetch a real order from the API for example data
    /** @param include_items if True, the order will include item details
        @return the most recent order, or NOTHING if none found or on error
    */
    private *hash<auto> tryFetchRealOrder(bool include_items = False) {
        try {
            hash<auto> params = {
                "pageSize": 1,
                "sortBy": "ModifyDate",
                "sortDir": "DESC",
            };
            # If filtering by store, include it in the query
            if (store_id) {
                params.storeId = store_id;
            }

            hash<auto> response = doGet("/orders", params);
            if (response.orders && response.orders.typeCode() == NT_LIST && elements response.orders > 0) {
                return response.orders[0];
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "tryFetchRealOrder: error fetching order: %s",
                log_get_masked_exception_summary(ex));
        }
        return NOTHING;
    }

    #! Tries to fetch a real shipment from the API for example data
    /** @param include_items if True, the shipment will include item details
        @return the most recent shipment, or NOTHING if none found or on error
    */
    private *hash<auto> tryFetchRealShipment(bool include_items = False) {
        try {
            hash<auto> params = {
                "pageSize": 1,
                "sortBy": "CreateDate",
                "sortDir": "DESC",
            };
            # If filtering by store, include it in the query
            if (store_id) {
                params.storeId = store_id;
            }
            # Include shipment items if requested
            if (include_items) {
                params.includeShipmentItems = "true";
            }

            hash<auto> response = doGet("/shipments", params);
            if (response.shipments && response.shipments.typeCode() == NT_LIST && elements response.shipments > 0) {
                return response.shipments[0];
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "tryFetchRealShipment: error fetching shipment: %s",
                log_get_masked_exception_summary(ex));
        }
        return NOTHING;
    }

    #! Maps an order from the API to order event data format
    /** @param order the order data from the API
        @param event_type the event type (e.g., EVENT_ORDER_NOTIFY)
        @param webhook_type the webhook type (e.g., WEBHOOK_ORDER_NOTIFY)
        @return the mapped event data
    */
    private hash<auto> mapOrderToEventData(hash<auto> order, string event_type, string webhook_type) {
        return {
            "event": event_type,
            "resource_url": sprintf("https://ssapi.shipstation.com/orders?orderNumber=%s",
                encode_url(order.orderNumber ?? "", True)),
            "resource_type": webhook_type,
            "orderId": order.orderId,
            "orderNumber": order.orderNumber,
            "orderKey": order.orderKey,
            "orderDate": order.orderDate,
            "orderStatus": order.orderStatus,
            "customerEmail": order.customerEmail,
            "shipTo": order.shipTo,
            "billTo": order.billTo,
            "orderTotal": order.orderTotal,
            "storeId": order.advancedOptions.storeId ?? order.storeId,
        };
    }

    #! Maps a shipment from the API to ship event data format
    /** @param shipment the shipment data from the API
        @param event_type the event type (e.g., EVENT_SHIP_NOTIFY)
        @param webhook_type the webhook type (e.g., WEBHOOK_SHIP_NOTIFY)
        @return the mapped event data
    */
    private hash<auto> mapShipmentToEventData(hash<auto> shipment, string event_type, string webhook_type) {
        return {
            "event": event_type,
            "resource_url": sprintf("https://ssapi.shipstation.com/shipments?shipmentId=%d",
                shipment.shipmentId ?? 0),
            "resource_type": webhook_type,
            "shipmentId": shipment.shipmentId,
            "orderId": shipment.orderId,
            "orderNumber": shipment.orderNumber,
            "trackingNumber": shipment.trackingNumber,
            "carrierCode": shipment.carrierCode,
            "serviceCode": shipment.serviceCode,
            "shipDate": shipment.shipDate,
            "createDate": shipment.createDate,
            "shipmentCost": shipment.shipmentCost,
            "insuranceCost": shipment.insuranceCost,
            "voided": shipment.voided,
            "shipTo": shipment.shipTo,
            "weight": shipment.weight,
            "dimensions": shipment.dimensions,
        };
    }

    #! Returns fake example data for order events - to be overridden by subclasses
    private hash<auto> getFakeOrderExampleData() {
        return {
            "event": getEventType(),
            "resource_url": "https://ssapi.shipstation.com/orders?orderNumber=TEST-001",
            "resource_type": getWebhookEventType(),
            "orderId": 12345,
            "orderNumber": "TEST-001",
            "orderKey": "unique-key-001",
            "orderDate": 2026-01-15T10:30:00Z,
            "orderStatus": "awaiting_shipment",
            "customerEmail": "customer@example.com",
            "shipTo": {
                "name": "John Doe",
                "street1": "123 Main St",
                "city": "Austin",
                "state": "TX",
                "postalCode": "78701",
                "country": "US",
            },
            "orderTotal": 99.99,
            "storeId": 12345,
        };
    }

    #! Returns fake example data for shipment events - to be overridden by subclasses
    private hash<auto> getFakeShipmentExampleData() {
        return {
            "event": getEventType(),
            "resource_url": "https://ssapi.shipstation.com/shipments?shipmentId=12345",
            "resource_type": getWebhookEventType(),
            "shipmentId": 12345,
            "orderId": 54321,
            "orderNumber": "TEST-001",
            "trackingNumber": "1Z999AA10123456784",
            "carrierCode": "ups",
            "serviceCode": "ups_ground",
            "shipDate": ShipStationDateType::parse("2026-01-15"),
            "createDate": 2026-01-15T10:30:00Z,
            "shipmentCost": 12.50,
            "insuranceCost": 0.00,
            "voided": False,
            "shipTo": {
                "name": "John Doe",
                "street1": "123 Main St",
                "city": "Austin",
                "state": "TX",
                "postalCode": "78701",
                "country": "US",
            },
            "weight": {
                "value": 2.5,
                "units": "pounds",
            },
            "dimensions": {
                "length": 10,
                "width": 8,
                "height": 4,
                "units": "inches",
            },
        };
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

#! Registers and deletes the webhook of a trigger at ShipStation
/** This is not done by the trigger itself, as the trigger can be deleted while its start still registers the webhook
*/
class ShipStationWebhooks inherits Logger::LoggerWrapper {
    private:internal {
        #! The REST client
        ShipStationRestClient::ShipStationRestClientIo rest;
    }

    #! Creates the object
    /** @param rest the REST client
        @param logger the logger of the trigger
    */
    constructor(ShipStationRestClient::ShipStationRestClientIo rest, *LoggerInterface logger) {
        self.rest = rest;
        # not with setLogger(): this object is made for its trigger, also if a sandbox calls the trigger, and
        # setLogger() allows no logger of the host then
        self.logger = logger;
    }

    #! Registers a webhook with ShipStation
    /** @param body the body of the request

        @return the ID of the webhook
    */
    string registerWebhook(hash<auto> body) {
        string id = DataProvider::WebhookDelivery::getRegistrationId(
            checkResponse(rest.restPost("/webhooks/subscribe", body)));
        # raises nothing, as the ID must reach the state of the trigger
        DataProvider::WebhookDelivery::logRegistration(logger, "ShipStationBaseEventDataProvider", body.target_url, id,
            body.event);
        return id;
    }

    #! Deletes a webhook; an error of the service is only logged
    /** @param id the ID of the webhook
    */
    deleteWebhook(string id) {
        try {
            checkResponse(rest.restDel("/webhooks/" + encode_url(id, True), NOTHING));
            log(LoggerLevel::INFO, "ShipStationBaseEventDataProvider: deleted ShipStation webhook %s",
                DataProvider::WebhookTriggerState::getShownRegistration(id));
        } catch (hash<ExceptionInfo> ex) {
            if (DataProvider::WebhookDelivery::isStop(ex)) {
                # the state of the trigger keeps the webhook for the next stop
                rethrow;
            }
            DataProvider::WebhookDelivery::logDeletionError(logger, "ShipStationBaseEventDataProvider", id, ex);
        }
    }

    #! Returns the body of an answer, and raises an exception if the answer is an error, which a client can return, too
    private static auto checkResponse(hash<auto> response) {
        auto body = response.body;
        if (response.status_code >= 300) {
            *string message;
            if (body.typeCode() == NT_HASH) {
                foreach string key in (("Message", "message", "ExceptionMessage")) {
                    if (body{key}.typeCode() == NT_STRING && body{key}.val()) {
                        message = body{key};
                        break;
                    }
                }
            }
            throw "SHIPSTATION-API-ERROR",
                message ?? sprintf("ShipStation API error (HTTP %d)", response.status_code), {
                    "status_code": response.status_code,
                    "body": body,
                };
        }
        return body;
    }
}

} # namespace ShipStationDataProvider
