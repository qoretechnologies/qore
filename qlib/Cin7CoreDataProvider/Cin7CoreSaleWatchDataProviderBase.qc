# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreSaleWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Base class for the triggers that report parts of sales: invoices, credit notes, payments or shipments
/** The service has a list of the changed sales, but not of their parts: these take one request for each sale.  The
    trigger makes it only if the list shows a change of the parts that it reports.  If a poll has not enough requests
    for all changed sales, the next one goes on.

    @since Cin7CoreDataProvider 1.5
*/
public class Cin7CoreSaleWatchDataProviderBase inherits Cin7CoreWatchDataProviderBase {
    private {
        #! The value of getState() for a sale without a part that the trigger reports
        const StateNone = "-";

        #! The state that is stored for a sale while its parts are reported; it is different from all others
        const StateUnfinished = "?";

        #! Is stored before the IDs of the parts if older parts of the sale can be found the next time it is read
        /** The sale could not be read yet, or an earlier start date has taken the trigger back
        */
        const PartsUnread = "!";

        #! Is stored before the ID of a part that was not reported, as it was made before @ref start
        const NotReported = "-";

        #! The parts from before this time are not reported if the trigger has not found their sale before
        /** This is the start of the trigger, or the last time when known sales were dropped from the position
        */
        date start;
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest, *hash<auto> options)
            : Cin7CoreWatchDataProviderBase(rest, options) {
        start = since;
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn, *hash<auto> options)
            : Cin7CoreWatchDataProviderBase(conn, options) {
        start = since;
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreWatchDataProviderBase(options) {
        start = since;
    }

    #! Returns the request for the list
    private hash<auto> getListRequest() {
        return {
            "path": "/saleList",
            "params": {"UpdatedSince": since},
            "list": "SaleList",
        };
    }

    #! Get the unique ID from a sale of the list
    string getRecordId(hash<auto> record) {
        return record.SaleID ?? "";
    }

    #! Returns the values of a sale in the list that change with the parts that the trigger reports
    /** @param sale the sale as in the list

        @return the values, or @ref nothing if the sale has no such part
    */
    abstract private *list<auto> getPartValues(hash<auto> sale);

    #! Reads the parts of a sale that the trigger reports; makes one request
    /** @param sale the sale as in the list

        @return a list of hashes with the following keys:
        - \c id: identifies the part; without spaces
        - \c time: a time before which the part was surely made, if the service gives one
        - \c record: the data of the event
    */
    abstract private list<hash<auto>> getParts(hash<auto> sale);

    #! Returns the parts that stay known
    /** @param done the IDs of the known parts of the sale, with @ref NotReported before the ones that were not reported
        @param current the IDs of its parts now, in both forms

        @return all of them: a part is reported once
    */
    private list<string> getRemembered(list<string> done, list<string> current) {
        return done;
    }

    #! Reports the parts of a sale that were not reported yet
    /** The position has the state of the sale and the IDs of its known parts, separated by spaces. A sale that cannot
        be read has a state, too, so that it does not take a request in each poll
    */
    private bool reportRecord(hash<auto> record, reference<hash<string, string>> delivered) {
        string id = getRecordId(record);
        if (!id) {
            # the parts of a sale cannot be read without its ID
            return True;
        }
        *list<string> known = delivered{id} ? delivered{id}.split(" ") : NOTHING;
        *list<auto> values = getPartValues(record);
        string state = values ? getRecordDigest({"values": values}).substr(0, 16) : StateNone;
        if (known[0] != state) {
            *list<hash<auto>> parts = ();
            if (values) {
                if (requests_left < 1) {
                    return False;
                }
                --requests_left;
                parts = getPartsOfSale(record);
            }
            list<string> done = known ? known[1..] : (PartsUnread,);
            # what is known stays known if the sale cannot be read now
            if (exists parts) {
                bool unread = done[0] == PartsUnread;
                list<string> ids = map $1.id, parts;
                done = getRemembered(unread ? done[1..] : done, ids + (map NotReported + $1, ids));
                if (unread) {
                    # the parts can be older than the trigger
                    done += map NotReported + $1.id, parts, $1.time && $1.time <= start && !inlist($1.id, done);
                }
            }
            delivered{id} = ((StateUnfinished,) + done).join(" ");
            foreach hash<auto> part in (parts) {
                if (inlist(part.id, done) || inlist(NotReported + part.id, done)) {
                    continue;
                }
                if (isStopping()) {
                    return False;
                }
                notifyObservers(getEventName(), part.record);
                # if the poll ends here, the next one reads the sale again and goes on with the next part
                done += part.id;
                delivered{id} = ((StateUnfinished,) + done).join(" ");
            }
            known = (state,) + done;
        }
        # moved to the end: the first sales are the ones that commitCheckpoint() drops
        remove delivered{id};
        delivered{id} = known.join(" ");
        return True;
    }

    #! Returns the parts of a sale, or @ref nothing if the service does not give the sale
    private *list<hash<auto>> getPartsOfSale(hash<auto> sale) {
        try {
            return getParts(sale);
        } catch (hash<ExceptionInfo> ex) {
            # the other sales are not held up by this one; it is read again when it changes
            if (ex.arg.typeCode() == NT_HASH && inlist(ex.arg.status_code, (400, 404))) {
                log(LoggerLevel::WARN, "sale %y cannot be read and is left out: %s", sale.SaleID,
                    log_get_masked_exception_summary(ex));
                return;
            }
            rethrow;
        }
    }

    #! Returns the end of a day of the service, given as text
    /** The day is the one in the time zone of the company, where it can end 12 hours later than in UTC
    */
    private static *date getEndOfDay(*string day) {
        return day.val() ? date(day.substr(0, 10) + "T00:00:00Z") + 36h : NOTHING;
    }

    #! Drops the sales that were not found for the longest time
    private hash<string, string> dropRecords(hash<string, string> delivered, int found) {
        # these sales are not in the list that starts at this time: when one of them is found again, its parts from
        # before it have been reported already
        start = since;
        return Cin7CoreWatchDataProviderBase::dropRecords(delivered, found);
    }

    #! Returns the values that the position has besides those of the base class
    private hash<auto> getCheckpointValues() {
        return {"start": start};
    }

    #! Restores the position
    private restoreCheckpoint(hash<auto> checkpoint) {
        Cin7CoreWatchDataProviderBase::restoreCheckpoint(checkpoint);
        if (!exists checkpoint.start) {
            # an earlier version stored other IDs than those of the sales
            start = since;
            seen_ids = {};
            learn_changes = False;
            return;
        }
        if (checkpoint.start.typeCode() != NT_DATE || !checkpoint.start.absolute()) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid watch checkpoint; start must be an absolute date/time value";
        }
        start = checkpoint.start;
        if (since == checkpoint.since) {
            return;
        }
        # another start date has taken the place of the position: a later one only if the trigger still waited for the
        # stored one
        start = since > checkpoint.since ? since : min(start, since);
        # the parts that were not reported can be reported now
        foreach hash<auto> i in (seen_ids.pairIterator()) {
            list<string> known = i.value.split(" ");
            if (select known[1..], $1 == PartsUnread || $1.equalPartial(NotReported)) {
                seen_ids{i.key} = ((StateUnfinished, PartsUnread) + (select known[1..], $1 != PartsUnread
                    && !$1.equalPartial(NotReported))).join(" ");
            }
        }
    }

    #! Returns the first part of a sale on the first page of the list; makes no more than two requests
    private *hash<auto> getExampleRecord() {
        foreach hash<auto> sale in (getPage(1).records) {
            if (getPartValues(sale)) {
                return getParts(sale)[0].record;
            }
        }
    }
}

} # namespace Cin7CoreDataProvider
