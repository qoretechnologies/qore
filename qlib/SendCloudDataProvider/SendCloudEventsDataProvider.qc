# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SendCloudEventsDataProvider.qc SendCloud events container provider

/*  SendCloudEventsDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SendCloudDataProvider module
public namespace SendCloudDataProvider {

#! Events container data provider (children are polling watch providers)
public class SendCloudEventsDataProvider inherits SendCloudDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "events",
            "type": "SendCloudEventsDataProvider",
            "supports_children": True,
            "constructor_options": BaseConstructorOptions,
            "children_can_support_observers": True,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! The names of the options that belong to the connection; the actions of the events do not have them
        const ConnectionOptions = keys SendCloudDataProviderBase::BaseConstructorOptions;

        #! The classes of the events
        const ChildMap = {
            EVENT_PARCEL_STATUS_CHANGED:
                Class::forName("SendCloudDataProvider::SendCloudWatchParcelStatusChangedDataProvider"),
            EVENT_RETURN_UPDATED:
                Class::forName("SendCloudDataProvider::SendCloudWatchReturnUpdatedDataProvider"),
        };
    }

    constructor(*RestClientIo::RestClientIo rest) : SendCloudDataProviderBase(rest) {}

    string getName() { return ProviderInfo.name; }

    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given event provider or @ref nothing if the event is unknown
    /** The child carries the event's option declarations, and has the values of the options that are set on the
        event's action if it is created to start the event (see
        @ref DataProvider::DataProviderActionCatalog::createEventProvider()).  It is also created to list the
        events, before any value is set.
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (!cls) {
            return;
        }
        return DataProviderActionCatalog::createEventProvider(cls, rest, ConnectionOptions);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

} # namespace SendCloudDataProvider
