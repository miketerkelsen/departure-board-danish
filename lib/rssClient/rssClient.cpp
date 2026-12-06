/*
 * Departures Board (c) 2025-2026 Gadec Software
 *
 * rssClient Library
 *
 * https://github.com/gadec-uk/departures-board
 *
 * This work is licensed under Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International.
 * To view a copy of this license, visit https://creativecommons.org/licenses/by-nc-sa/4.0/
 */

#include <rssClient.h>
#include <xmlListener.h>
#include <boardText.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <WiFiClient.h>

rssClient::rssClient(sharedBufferSpace *sharedBuffer) : js(sharedBuffer) {}

// Trim leading and trailing spaces in-place
void rssClient::trim(char* str) {
    char* start = str;
    while (*start && isspace(static_cast<unsigned char>(*start)))
        ++start;

    char* end = start + strlen(start);
    while (end > start && isspace(static_cast<unsigned char>(*(end - 1))))
        --end;

    *end = '\0';

    if (start != str)
        memmove(str, start, end - start + 1);
}

// If the text ends in the first part of a multi-byte UTF-8 letter (strlcpy cut it), remove that part
static void dropIncompleteUtf8Tail(char* str) {
    size_t len = strlen(str);
    if (len == 0) return;
    size_t j = len - 1;
    while (j > 0 && ((unsigned char)str[j] & 0xC0) == 0x80) j--;   // back up to the lead byte
    unsigned char lead = (unsigned char)str[j];
    size_t need = (lead >= 0xF0) ? 4 : (lead >= 0xE0) ? 3 : (lead >= 0xC0) ? 2 : 1;
    if (len - j < need) str[j] = '\0';
}

// Load the RSS feed item titles
int rssClient::loadFeed(String url) {
    HTTPClient http;
    WiFiClient client;
    WiFiClientSecure clientSecure;

    unsigned long perfTimer = millis();
    int redirectCount = 0;
    const int maxRedirects = 5;

    clientSecure.setInsecure();
    http.setReuse(false);
    numRssTitles = 0;

    while (redirectCount < maxRedirects) {
        if (url.startsWith("https")) http.begin(clientSecure,url);
        else http.begin(client, url);
        int httpCode = http.GET();
        if (httpCode == HTTP_CODE_OK) {
            WiFiClient *stream = http.getStreamPtr();
            xmlStreamingParser parser;
            parser.setListener(this);
            parser.reset();
            js->currentKey[0] = '\0';
            js->objectCurrentKey[0] = '\0';
            js->currentPath[0] = '\0';
            tagLevel = 0;
            long dataReceived = 0;
            char c;
            unsigned long dataSendTimeout = millis() + 3000UL;

            while((stream->available() || http.connected()) && millis() < dataSendTimeout && numRssTitles < MAX_RSS_TITLES) {
                while (stream->available() && numRssTitles < MAX_RSS_TITLES) {
                    c = stream->read();
                    parser.parse(c);
                    dataReceived++;
                }
                delay(1);
            }

            http.end();
            if (millis() >= dataSendTimeout) {
                return UPD_TIMEOUT;
            }
            return UPD_SUCCESS;
            break;
        } else if (httpCode == HTTP_CODE_MOVED_PERMANENTLY ||
                   httpCode == HTTP_CODE_FOUND ||
                   httpCode == HTTP_CODE_TEMPORARY_REDIRECT ||
                   httpCode == HTTP_CODE_PERMANENT_REDIRECT) {
            // Handle redirect
            String newUrl = http.getLocation();
            http.end();  // End current request before retrying
            if (newUrl.length() == 0) {
                return UPD_HTTP_ERROR;
                break;
            }
            url = newUrl;
            redirectCount++;
        } else {
            http.end();
            return UPD_HTTP_ERROR;
            break;
        }
    }
    // never get here
    return UPD_SUCCESS;
}

void rssClient::startTag(const char *tag)
{
    tagLevel++;
    strcpy(js->arrayName,js->objectCurrentKey);
    strcpy(js->objectCurrentKey,js->currentKey);
    strlcpy(js->currentKey, tag, MAXKEYNAMESIZE);
    sprintf(js->currentPath,"%s/%s",js->objectCurrentKey,js->currentKey);
}

void rssClient::endTag(const char *tag)
{
    tagLevel--;
    strcpy(js->currentKey,js->objectCurrentKey);
    strcpy(js->objectCurrentKey,js->arrayName);
    js->arrayName[0] = '\0';
}

void rssClient::parameter(const char *param)
{
}

void rssClient::value(const char *value)
{
    if (strcmp(js->currentPath, "item/title") == 0) {
        char *t = rssTitle[numRssTitles];
        strlcpy(t,value,MAX_RSS_TITLE_SIZE);
        dropIncompleteUtf8Tail(t);   // the copy above may have cut a multi-byte letter in half
        convertFeedTextToBoardText(t);   // UTF-8 -> the board's single-byte text (aeoeaa etc.)
        trim(t);
        if (t[0] == '\0') return;   // nothing left to show
        numRssTitles++;
    }
}

void rssClient::attribute(const char *attr)
{
}
