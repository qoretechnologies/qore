# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JotformDataProvider module definition

/*  JotformPaymentEventDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JotformDataProvider module
public namespace JotformDataProvider {

#! JotForm payment event data provider - watches for payment submissions via webhooks
/** Note: JotForm webhooks only fire for payments made through the form UI, not for
    API-created submissions. This is a platform limitation.
*/
public class JotformPaymentEventDataProvider inherits JotformWebhookEventDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "JotformPaymentEventDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_observable": True,
        };

        #! Constructor options (full - includes base options for standalone construction)
        const ConstructorOptions = JotformDataProviderBase::BaseConstructorOptions + LocalOptions;

        #! Local options (event-specific only - for use when REST client is provided)
        const LocalOptions = {
            "formID": <DataProviderOptionInfo>{
                "display_name": "Form",
                "short_desc": "The form to watch for payments",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The ID of the form (with payment integration) to monitor for payments",
            },
        };
    }

    private {
        #! Payment event data type
        static JotformPaymentWebhookEventDataType paymentEventDataType();
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : JotformWebhookEventDataProvider(options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.formID) {
            formID = copts.formID.value ?? copts.formID;
        }
    }

    #! Creates the object with a REST client
    constructor(JotformRestClient::JotformRestClientIo rest, *hash<auto> options)
            : JotformWebhookEventDataProvider(rest) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", LocalOptions, options);
        if (copts.formID) {
            formID = copts.formID.value ?? copts.formID;
        }
    }

    #! Returns the data provider name
    string getName() {
        return EVENT_NEW_PAYMENT;
    }

    #! Returns the data provider description
    *string getDesc() {
        return "JotForm payment event data provider - triggers when a payment is received on a form";
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_NEW_PAYMENT: <DataProviderMessageInfo>{
                "desc": "A payment has been received on the form",
                "type": paymentEventDataType,
            },
        };
    }

    #! Returns example data for the given observable event
    private auto getExampleEventDataImpl(string event_id) {
        return {
            "submissionID": "5432109876543210987",
            "formID": formID ?? "123456789012345678",
            "formTitle": "Order Form",
            "ip": "192.168.1.100",
            "createdAt": "2025-01-15 10:30:45",
            "paymentType": "stripe",
            "paymentAmount": "99.99",
            "paymentCurrency": "USD",
            "paymentStatus": "COMPLETED",
            "transactionID": "txn_1234567890abcdef",
            "answers": {
                "1": {"name": "product", "answer": "Premium Plan", "type": "control_dropdown"},
                "2": {"name": "quantity", "answer": "1", "type": "control_number"},
            },
            "rawRequest": {},
        };
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the data of the payment of a submission
    /** @param submission the submission as the API has it

        @return the data of the first payment, or @ref nothing if the submission has none.  A value that JotForm does
        not give, such as the status, is not set
    */
    private *hash<auto> getEventFields(hash<auto> submission) {
        foreach auto answer in (getHash(submission.answers).values()) {
            *hash<auto> value = getHash(getHash(answer).answer);
            if (!value) {
                continue;
            }
            *hash<auto> details;
            if (value.paymentArray.typeCode() == NT_STRING) {
                try {
                    details = getHash(parse_json(value.paymentArray, json_peer_parse_options()));
                } catch (hash<ExceptionInfo> ex) {
                    # details that are too large for the memory limit are so each time: the event has none then
                    if (DataProvider::WebhookDelivery::isStop(ex) && ex.err != "SANDBOX-MEMORY-LIMIT") {
                        rethrow;
                    }
                    # the text is in the event, in the answers; it is not logged
                    log(LoggerLevel::WARN, "%s: cannot read the details of a payment of form %s", self.className(),
                        formID);
                }
            } else {
                details = getHash(value.paymentArray);
            }
            *hash<auto> payment = value + details;
            *string id = getText(payment.transactionid ?? payment.transactionID ?? payment.transactionId);
            if (!exists value.paymentArray && !id.val()) {
                continue;
            }
            *string type = getText(answer.type);
            return {
                "paymentType": type ? regex_subst(type, "^control_", "") : NOTHING,
                "paymentAmount": getText(payment.total),
                "paymentCurrency": getText(payment.currency),
                "paymentStatus": getText(payment.status),
                "transactionID": id,
            };
        }
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_WEBHOOK;
    }
}

} # namespace JotformDataProvider
