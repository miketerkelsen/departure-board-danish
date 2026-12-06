/*
 * Departures Board (c) 2025-2026 Gadec Software
 *
 * https://github.com/gadec-uk/departures-board
 *
 * This work is licensed under Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International.
 * To view a copy of this license, visit https://creativecommons.org/licenses/by-nc-sa/4.0/
 *
 * ESP32 "Mini" Board with 3.12" 256x64 OLED Display Panel with SSD1322 controller on-board.
 *
 * OLED PANEL     ESP32 MINI
 * 1 VSS          GND
 * 2 VCC_IN       3.3V
 * 4 D0/CLK       IO18
 * 5 D1/DIN       IO23
 * 14 D/C#        IO5
 * 16 CS#         IO26
 *
 * Optional TTP223 touch sensor connection:
 *
 * TTP223         ESP32 MINI
 * GND            GND
 * VCC            3.3V
 * I/O            IO34
 *
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <StreamString.h>
#include <Ticker.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <HTTPUpdateGitHub.h>
#include <FS.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <weatherClient.h>
#include <sharedDataStructs.h>
#include <responseCodes.h>
#include <boardText.h>
#include <rejseplanenClient.h>
#include <trafiklabClient.h>
#include <new>
#include <githubClient.h>
#include <rssClient.h>
#include <touchSensor.h>
#include <webgui/webgraphics.h>
#include <webgui/index.h>
#include <webgui/keys.h>
#include <webgui/editrss.h>
#include <webgui/rss.h>
#include <time.h>
#include <array>

#include <SPI.h>
#include <U8g2lib.h>

#define msDay 86400000 // 86400000 milliseconds in a day
#define msHour 3600000 // 3600000 milliseconds in an hour
#define msMin 60000 // 60000 milliseconds in a second

static AsyncWebServer server(80); // Hosting the Web GUI

// Shorthand for response formats
static const char contentTypeJson[] = "application/json";
static const char contentTypeText[] = "text/plain";
static const char contentTypeHtml[] = "text/html";

// Using NTP to set and maintain the clock
static struct tm timeinfo;
static const char defaultTimezone[] = "CET-1CEST,M3.5.0,M10.5.0/3"; // Denmark (CET/CEST)

// Default hostname
static const char defaultHostname[] = "DeparturesBoard";

// Local firmware updates via /update Web GUI
static const char updatePage[] =
"<script src='https://ajax.googleapis.com/ajax/libs/jquery/3.2.1/jquery.min.js'></script>"
"<html><body style=\"font-family:Helvetica,Arial,sans-serif\"><h2>Departures Board Manual Update</h2><p>Upload a <b>firmware.bin</b> file.</p>"
"<form method='POST' action='#' enctype='multipart/form-data' id='upload_form'>"
   "<input type='file' name='update'>"
        "<input type='submit' value='Update'>"
    "</form>"
 "<div id='prg'>progress: 0%</div>"
 "<script>"
  "$('form').submit(function(e){"
  "e.preventDefault();"
  "var form = $('#upload_form')[0];"
  "var data = new FormData(form);"
  " $.ajax({"
  "url: '/update',"
  "type: 'POST',"
  "data: data,"
  "contentType: false,"
  "processData:false,"
  "xhr: function() {"
  "var xhr = new window.XMLHttpRequest();"
  "xhr.upload.addEventListener('progress', function(evt) {"
  "if (evt.lengthComputable) {"
  "var per = evt.loaded / evt.total;"
  "$('#prg').html('Progress: ' + Math.round(per*100) + '%');"
  "}"
  "}, false);"
  "return xhr;"
  "},"
  "success:function(d, s) {"
  "console.log('success!')"
 "},"
 "error: function (a, b, c) {"
 "}"
 "});"
 "});"
 "</script></body></html>";

// /upload page
static const char uploadPage[] =
"<html><body style=\"font-family:Helvetica,Arial,sans-serif\">"
"<h2>Upload a file to the file system</h2><form method='post' enctype='multipart/form-data'><input type='file' name='name'>"
"<input class='button' type='submit' value='Upload'></form></body></html>";

// /success page
static const char successPage[] =
"<html><body style=\"font-family:Helvetica,Arial,sans-serif\"><h3>Upload completed successfully.</h3>\n"
"<p><a href=\"/dir\">List file system directory</a></p>\n"
"<h2>Upload another file</h2><form method=\"post\" action=\"/upload\" enctype=\"multipart/form-data\"><input type=\"file\" name=\"name\"><input class=\"button\" type=\"submit\" value=\"Upload\"></form>\n"
"</body></html>";

#define SCREEN_WIDTH 256 // OLED display width, in pixels
#define SCREEN_HEIGHT 64 // OLED display height, in pixels
#define DIMMED_BRIGHTNESS 1 // OLED display brightness level when in sleep/screensaver mode

U8G2_SSD1322_NHD_256X64_F_4W_HW_SPI u8g2(U8G2_R0, /* cs=*/ GPIO_NUM_26, /* dc=*/ GPIO_NUM_5, /* reset=*/ U8X8_PIN_NONE);

// Vertical line positions on the OLED display (National Rail)
#define LINE0 0
#define LINE1 13
#define LINE2 28
#define LINE3 41
#define LINE4 55

// Vertical line positions on the OLED display (Underground)
#define ULINE0 0
#define ULINE1 15
#define ULINE2 28
#define ULINE3 41
#define ULINE4 56
#define LETBANE_RULE_Y 53   // Letbane board: the full-width rule just above the clock (the clock's digits sit on the bottom rows)
// Letbane board text (everything except the header): the same custom font the Tog mode's primary row uses
// (NatRailTall12, 9px capitals; ASCII only, so å/æ/ø/Å... are borrowed from the matching stock 6x13 font, as there).
// It used to be the larger Underground10, briefly the small row font (7px capitals), then stock fonts. Capitals start
// on the same row as the small font's did, so LETBANE_DY is 0; the rows are 13px apart and this font plus its
// descenders is 13px tall, so the rows touch but don't overlap - which is also why each row only clears its own 13px.
#define LETBANE_FONT NatRailTall12
#define LETBANE_ACCENT u8g2_font_6x13_tf
#define LETBANE_DY 0

static Ticker restartTimer; // used to schedule reboots

//
// Custom fonts - replicas of those used on the real display boards
//
static const uint8_t NatRailSmall9[1329] U8G2_FONT_SECTION("NatRailSmall9") =
  "\221\0\3\2\4\4\4\5\5\11\11\0\0\11\0\11\2\1E\2\214\5\30 \5\0\230)!\7q("
  "%\6%\42\10\63h)\22K\0#\17u(mJI\62(\225A)%\11\0$\14u(\255\262"
  "\245\266%\311\26\1%\14t(+\42E\212\244H\221\2&\16u(m\244\222\224$R\22EJ\0"
  "'\6\61h%\6(\11s(\251\222R\255\0)\11s()\262R\245\4*\12U\70-\222\312b"
  "Y\32+\12U\70\255\302h\220\302\10,\7\62\10g\22\5-\6\23X)\6.\6\21(%\2/"
  "\13t(\353\42)\222\42)\3\60\12u(m\226\314[\262\0\61\11s)m\22\251\313\0\62\13u"
  "(m\226,\314\332\6\1\63\14u(m\226,\214T-Y\0\64\15u(\355\62))%\203\26&"
  "\0\65\13u(-\216C\32j\311\2\66\15u(m\226L\34\222LK\26\0\67\12u(-\6\61"
  "+\66\1\70\15u(m\226LK\226LK\26\0\71\15u(m\226LK\206PK\26\0:\7A"
  "\70%\242\0;\7R(gR\5<\10t(\353\242\306\6=\10\64H+\206p\10>\11t(+"
  "\302\246\66\0?\14u(m\226,\214\264\34\212\0@\14u(m\226\314\222(C\272\0A\13u("
  "m\226L\33\206\314\26B\15u(-\206$\323\6%\323\6\5C\13u(m\226LlK\26\0D"
  "\13u(-\206$\363\66(\0E\13u(-\216\341\220\204\341 F\13u(-\216\341\220\204E\0"
  "G\15u(m\226LL\206LK\26\0H\13u(-\62\333\60d\266\0I\7q(%\16\1J"
  "\11u(-;j\311\2K\15u(-\62))iIT\311\2L\11u(-\302\36\7\1M\13"
  "u(-\262eI\64\267\0N\13u(-\262II\244\315\26O\12u(m\226\314[\262\0P\14"
  "u(-\206$\323\6%,\2Q\13\225\10m\226\314[\62\246\1R\15u(-\206$\323\6\245T"
  "\311\2S\13u(m\226L]\265d\1T\11u(-\6)\354\11U\11u(-\62\337\222\5V"
  "\12u(-\62oI-\2W\13u(-\62\227DIn\1X\14u(-\62-\251UjZ\0"
  "Y\13u(-\62-\251\205M\0Z\12u(-\6\61\353\70\10[\10r('\226.\2\134\12t"
  "(+\62-\323\62-]\10r(\63\224.\3^\6#xi\32_\7\24\30+\206\0`\7\42x"
  "'\242\0a\12U(m\326d\320\222!b\13u(-\302\212I\323\6\5c\11U(m\6\261:"
  "\4d\13u(-+\246MK\206\0e\12U(m\226l\30\322!f\12t(\253*\245)+\1"
  "g\14u\10m\6\315\226\14\341\240\0h\12u(-\302\212I\263\5i\7q(%\222Aj\13\224"
  "\10\353r k\223\22\5k\13t(+\262\222\222HI)l\7q(%\16\1m\12U(m\272"
  "(\211\246\5n\11U(-\22\223f\13o\12U(m\226\314\226,\0p\14u\10-\206$\263\15"
  "J\30\2q\13u\10m\6\315\226\14a\1r\11U(-\22\223X\4s\11U(m\6\365\240\0"
  "t\13t(k\262hH\262\242\0u\11U(-\62'E\11v\12U(-\62[R\213\0w\14"
  "U(-\62%Q\22\245\13\0x\12U(-\262\244V\251\5y\13u\10-\62\267d\10\7\5z"
  "\11U(-\6\255m\20{\12s(\251\222(\311\242,|\7q(%\16\1}\13s()\262("
  "K\242$\2~\10%XmL\11\0\15u(-\222\254R\214\222(Q\12\200\5\0\10!\201\14"
  "e)\361\222A\213\262A\311\0\202\10B\10g*\12\0\203\5\0\10!\204\11D\10kzQ\22\0"
  "\205\7\25(-\222\2\206\15v(o\206$\64\16\17I\224\0\207\16w(\261\266\244)\262\250I\226"
  "M\0\210\21\210\30\63\323!\213\222d\213\262\245\224\15i\10\211\5\0\10!\212\5\0\10!\213\5\0"
  "\10!\214\5\0\10!\215\15u(/NK\242)C\62\14\2\216\16u(/\16\221\62(\203\42\15"
  "C\0\217\14w(\61\336\246\310\242n\303\1\220\6\63N?\36\221\7\62h'\222(\222\7\62hg"
  "\22\5\223\10\64h+\222\246$\224\10\64hkZ\224\4\225\6\63H)\36\226\7\25X-\6\1\227"
  "\5\0\10!\230\5\0\10!\231\5\0\10!\232\5\0\10!\233\5\0\10!\234\5\0\10!\235\5\0"
  "\10!\236\5\0\10!\237\5\0\10!\240\5\0\10!\241\5\0\10!\242\5\0\10!\243\14u(\255"
  "\244J\66Da\66\10\244\5\0\10!\245\5\0\10!\246\5\0\10!\247\5\0\10!\250\5\0\10!"
  "\251\5\0\10!\252\5\0\10!\253\5\0\10!\254\5\0\10!\255\5\0\10!\256\5\0\10!\257\5"
  "\0\10!\260\12DXk\224HJ\24\0\0\0\0";

static uint8_t NatRailTall12[1102] U8G2_FONT_SECTION("NatRailTall12") =
  "c\0\3\2\4\4\2\5\5\11\14\0\375\11\375\11\0\1Q\2\235\4\65 \5\0f\12!\7\221B"
  "\211C\22\42\7#^\212D\11#\21\225B\233R\222\14J)\211\222dPJI\2$\17\225B\253"
  "l)%\331\226DI\262E\0%\12\225B\313i\312:\35\1&\20\225B\33\251\22%Q$%\211"
  "\224D\221\22'\6!^\11\1(\11\223B\252\244\324\255\0)\11\223B\212\254\324\245\4*\14uF"
  "\253Je\261,M\21\0+\12UJ\253\60\32\244\60\2,\7\62\272\231D\1-\6\23R\212\1."
  "\6!B\11\1/\11\225B\313\266\216E\0\60\12\225B\233%\363[\262\0\61\11\223C\233D\352\313"
  "\0\62\13\225B\233%\13k\35\7\1\63\15\225B\233%\13Kj\250%\13\0\64\16\225B\273LJ"
  "JI\224\14ZX\1\65\15\225B\213c\70\244a\250%\13\0\66\15\225B\233%\23\303!\311l\311"
  "\2\67\15\225B\213A\254\205Y\230\205\31\0\70\15\225B\233%\263%KfK\26\0\71\15\225B\233"
  "%\263%C\30j\311\2:\6QJ\11E;\10b\306\231Z\242\0<\10t\306\272\250\261\1=\10"
  "\64\316\212!\34\2>\10t\306\212\260\251\15?\14\225B\233%\13k\305\34\212\0@\16\225B\233%"
  "\263$J\242\14a\272\0A\13\225B\233%\263\15C\346\26B\15\225B\213!\311l\203\222\331\6\5"
  "C\13\225B\233%\23{K\26\0D\13\225B\213!\311\374\66(\0E\13\225B\213cqH\302\342"
  " F\13\225B\213cqH\302F\0G\14\225B\233%\23K\233-Y\0H\13\225B\213\314m\30"
  "\62\267\0I\6\221B\211\7J\11\225B\313>j\311\2K\16\225B\213\60\223\222\222\246%Q%\13"
  "L\11\225B\213\260\37\7\1M\14\225B\213lY\22%\321\274\5N\15\225B\213l\232\224DI\244"
  "\233\26O\12\225B\233%\363[\262\0P\14\225B\213!\311l\203\22\66\2Q\13\265:\233%\363["
  "\62\246\1R\16\225B\213!\311l\203R\252dZ\0S\14\225B\233%S\325\242\226,\0T\11\225"
  "B\213A\12\373\11U\11\225B\213\314\337\222\5V\12\225B\213\314oI-\2W\13\225B\213\314\227"
  "DIn\1X\16\225B\213LKJIV\211\222\232\26Y\14\225B\213LKJI\26v\2Z\13"
  "\225B\213A\254u\14\7\1[\10\222\302\211\245/\2\134\11\225B\213\260\332\261\0]\10\222\302\11\245"
  "/\3^\6#^\232\6_\6\25>\213A`\6\42\336\211(a\13eB\233\65\31\64-\31\2b"
  "\14\225B\213\260\305\244i\223\242\0c\11eB\233Al\35\2d\13\225B\313\26\323fR\224\0e"
  "\14eB\233%\33\206\60K\26\0f\13\224\302*%\213\206$\353\4g\15\225\66\33\323fR\224P"
  "K\26\0h\12\225B\213\260\305\244\271\5i\7\201B\211d\30j\13\264\266\272\34\310z\223\22\5k"
  "\15\225B\213\260))iIT\311\2l\6\221B\211\7m\15eB\13\245EI\224DI\224\2n"
  "\11eB\213\304\244\271\5o\12eB\233%sK\26\0p\15\225\66\213\304\244i\223\242\204E\0q"
  "\13\225\66\33\323fR\224\260\1r\11eB\213\304$\66\2s\12eB\233%]\265d\1t\12\204"
  "\302\232,\32\222\254Qu\11eB\213\314\223\242\4v\14eB\213LKJI\26F\0w\16eB"
  "\213$Q\22%Q\22\245\13\0x\13eB\213,\251\205YR\13y\14\225\66\213\314\223\242\204Z\262"
  "\0z\12eB\213A\314\332\6\1{\21\227B\234,\321\226\245\247\310\242&Y\222,\1|\6\221B"
  "\213\7}\17\266\66\273\70\31\306:\26\206\303\22g\0~\21\226\302\233!\31\206P\34\36\24e\30\222"
  "(\1\16\226\302\213$\314\224(\315\222,\351?\200\24\231B\255AK\223L\222B)\224BMJ"
  "\322l\220\0\201\24\231>\255AK\223,\323\62-\323\26\35H\322l\220\0\202\22\231>\335t\320*"
  "\311\30\245Q\270\324\262AM\1\0\0\0";

static const uint8_t NatRailClockSmall7[137] U8G2_FONT_SECTION("NatRailClockSmall7") =
  "\12\0\3\3\3\3\3\1\5\7\7\0\0\7\0\7\0\0\0\0\0\0p\60\12?\343Td\274I*"
  "\0\61\10\274\343HF\272\20\62\13?\343TdRIE*=\63\14?\343TdR\331\230&\251\0"
  "\64\14?\343\315H\22%\311Q*\1\65\13?c\34\244f)MR\1\66\14?\343TdT\213\214"
  "&\251\0\67\11?c\134\205Z\325\0\70\15?\343Td\64IEF\223T\0\71\14?\343Td\64"
  "\211\225&\251\0\0\0\0";

static const uint8_t NatRailClockLarge9[177] U8G2_FONT_SECTION("NatRailClockLarge9") =
  "\13\0\4\3\4\4\3\2\5\11\11\0\0\11\0\11\0\0\0\0\0\0\230\60\13\231T\307\205\24\277\222"
  "\270\0\61\11\224W\207\304\210\276 \62\16\231T\307\205\224\234\212\13\71u\7\2\63\17\231T\307\205\224"
  "\234\232B\71*\211\13\0\64\23\231T\327\24\221\204\214\210\32\11!\211\3\61\71\11\0\65\20\231T\307"
  "\301\234\334A\240\34\25\225\304\5\0\66\20\231T\307\205\24\235\334A\204\24+\211\13\0\67\14\231T\303"
  "\201\234\252Ur\32\1\70\17\231T\307\205\24+\211\13)V\22\27\0\71\20\231T\307\205\24+\211\203"
  "\70\71*\211\13\0:\7r\235\2\31\1\0\0\0";

static const uint8_t Underground10[1335] U8G2_FONT_SECTION("Underground10") =
  "\221\0\3\2\3\4\4\5\5\11\12\0\377\11\377\11\0\1^\2\310\5\36 \5\0\314\25!\7I\204"
  "\22\207$\42\7\23\274\24\211\22#\21M\204\66\245$\31\224R\22%\311\240\224\222\4$\17M\204V"
  "\331RJ\262-\211\222d\213\0%\12M\204\226\323\224u:\2&\17F\204\67Z\324\246E\211\226D"
  "I\42\5'\10\42\254\23C\242\0(\10J\204\63J\237\2)\11J\204\23Q\322\213\2*\14=\214"
  "V\225\312AY\232\42\0+\12-\224Va\64Ha\4,\10\42|\23C\242\0-\7\15\244\26\203"
  "\0.\7\22\204\23C\0/\10?\214\327i\237\1\60\14N\204\67C\22\372\61\31\22\0\61\7J\205"
  "\67K?\62\14N\204\67C\22\246\305\216\303\0\63\16N\204\67C\22\246\245\71\25\223!\1\64\16N"
  "\204\227\241\226D\225,\31\306\264\2\65\16N\204\27\207\64\35\344\64\25\223!\1\66\17N\204\67C\22"
  "\252\351\240\204\306dH\0\67\12N\204\27\327b\257)\0\70\17N\204\67C\22\32\223!\11\215\311\220"
  "\0\71\17N\204\67C\22\32\223AM\305dH\0:\10\62\214\23C\70\4;\11:\204\23C\250("
  "\0<\10<\214uQc\3=\10\34\234\25C\70\4>\11<\214\25aS\33\0?\15M\204\66K"
  "\246\205Y\61\207\42\0@\16M\204\66KfI\224D\31\302t\1A\14N\204\67C\22\32\207At"
  "\14B\16N\204\27\203\22\32\207%\64\16\13\0C\14N\204\67C\22\252=&C\2D\13N\204\27"
  "\203\22\372qX\0E\14N\204\27\207\264:\14iu\30F\14N\204\27\207\264:\14i+\0G\16"
  "N\204\67C\22\252\225A\64&C\2H\13N\204\27\241\343\60\210\216\1I\11K\204\24K\324\227\1"
  "J\12M\204\226=jZ\262\0K\20N\204\27\241\226D\225LL\262\250\226\204\1L\11N\204\27i"
  "\277\16\3M\16O\204\30\351\266T\244H\212T\327\0N\15N\204\27\241\270)\221\224h\243\61O\14"
  "N\204\67C\22\372\61\31\22\0P\14N\204\27\203\22\32\207%m\5Q\14V|\67C\22\372)I"
  "\206\70R\16N\204\27\203\22\32\207\245\26\325\222\60S\17N\204\67C\22\252\361\20\247b\62$\0T"
  "\12O\204\30\207,\356\67\0U\12N\204\27\241?&C\2V\14O\204\30\251\257IVI\63\0W"
  "\16O\204\30\251\247H\212\244H\351\226\0X\16O\204\30\251\232d\225\264\222UR\65Y\14O\204\30"
  "i\222U\322\270\67\0Z\13O\204\30\207\70\355\363\60\4[\10J\204\23K_\4\134\11M\204\26a"
  "\265c\1]\10J\204\23J_\6^\6\23\274\64\15_\7\15|\26\203\0`\7\42\254\23\203\24a"
  "\13\65\214\66k\62hZ\62\4b\14E\214\26a\70$\231\333\240\0c\12\65\214\66K&\326\222\5"
  "d\13E\214\226\225AsK\206\0e\14\65\214\66K\66\14a\226,\0f\13L\204UJ\26MY"
  "'\0g\14E|\66K\346\226\14a\262\0h\13M\204\26a\70$\231o\1i\7A\214\22\311\60"
  "j\11S|Ti\324\323\2k\15E\214\26a))iIT\311\2l\10C\214\24Q\337\4m\16"
  "\67\214\30\213\22ER$ER$\25n\11\65\214\26C\222y\13o\12\65\214\66K\346\226,\0p"
  "\14E|\26C\222\271\15J\30\2q\13E|\66K\346\226\14a\1r\12\64\214\25\311\20em\0"
  "s\12\65\214\66K\272j\311\2t\13D\214\65Y\64$Y\243\0u\11\65\214\26\231\267d\10v\12"
  "\65\214\26\231[R\213\0w\13\67\214\30\251S\244tK\0x\13\65\214\26YR\13\263\244\26y\13"
  "E|\26\231\267d\10\7\5z\12\65\214\26\203V\314\262A{\13K\204TIT\311\242Z\0|\6"
  "I\204\26\17}\13K\204\24YTK\242J\4~\21N\204\67C\62\14\241\70<(\312\60$Q\2"
  "\16N\204\27I\230)Q\232%Y\322\200\5\0\204\20\201\10\25\204\26I\242\24\202\5\0\204\20"
  "\203\5\0\204\20\204\5\0\204\20\205\5\0\204\20\206\5\0\204\20\207\5\0\204\20\210\5\0\204\20\211\5"
  "\0\204\20\212\5\0\204\20\213\5\0\204\20\214\5\0\204\20\215\5\0\204\20\216\5\0\204\20\217\5\0\204"
  "\20\220\6\33\237\37\17\221\5\0\204\20\222\5\0\204\20\223\5\0\204\20\224\5\0\204\20\225\5\0\204\20"
  "\226\5\0\204\20\227\5\0\204\20\230\5\0\204\20\231\5\0\204\20\232\5\0\204\20\233\5\0\204\20\234\5"
  "\0\204\20\235\5\0\204\20\236\5\0\204\20\237\5\0\204\20\240\5\0\204\20\241\5\0\204\20\242\5\0\204"
  "\20\243\14=\214VR%\33\242\60\33\4\244\5\0\204\20\245\5\0\204\20\246\5\0\204\20\247\5\0\204"
  "\20\250\5\0\204\20\251\5\0\204\20\252\5\0\204\20\253\5\0\204\20\254\5\0\204\20\255\5\0\204\20\256"
  "\5\0\204\20\257\5\0\204\20\260\12-\244\66KfK\26\0\0\0\0";

static const uint8_t UndergroundClock8[150] U8G2_FONT_SECTION("UndergroundClock8") =
  "\13\0\3\3\3\4\2\2\5\7\10\0\0\10\0\10\0\0\0\0\0\0}\60\12G\305\251\310\370&\251"
  "\0\61\10\304\305\222\234\364\0\62\15G\305\251\310\244B\331L(;\10\63\15G\305\251\310\244\42\62\215"
  "&\251\0\64\15G\305\24\316H\22%\311Q*\1\65\14G\305\70\310\250f\32MR\1\66\14G\305"
  "\251\310\250\26\31\233\244\2\67\12G\305\70\310\204z\225\2\70\15G\305\251\310h\222\212\214MR\1\71"
  "\15G\305\251\310h\22+\215&\251\0:\6\262\257 \22\0\0\0";


// Danish weekday/month names - strftime()'s %a/%b/%B always come out in English on this platform
// (the ESP32 Arduino/newlib build has no da_DK locale data compiled in, so setlocale() can't help
// here), so these are built by hand and substituted in for Danish modes instead.
static const char* const dkWeekdayShort[7] = {"S\xF8n","Man","Tir","Ons","Tor","Fre","L\xF8r"}; // tm_wday: 0=Sunday. \xF8 = Latin-1 ø (drawn via drawMixedStr/getMixedStringWidth so only the ø glyph borrows a stock font)
static const char* const dkMonthShort[12] = {"Jan","Feb","Mar","Apr","Maj","Jun","Jul","Aug","Sep","Okt","Nov","Dec"};
static const char* const dkMonthLong[12] = {"januar","februar","marts","april","maj","juni","juli","august","september","oktober","november","december"};

#define LETBANE_PRODUCTS 2048          // Rejseplanen product bitmask: bit 11 (Letbane)
#define DKBUS_PRODUCTS 32              // Rejseplanen product bitmask: bit 5 (Bus)
#define STOG_PRODUCTS 16               // Rejseplanen product bitmask: bit 4 (S-tog) - MODE_STOG's dedicated board is always S-tog-only
#define METRO_PRODUCTS 1024            // Rejseplanen product bitmask: bit 10 (Metro) - confirmed against the live API (catOut "MET", cls 1024)

// DK Tog/Letbane only ever show one departure at a time (rotating through a "next departure" slot,
// same as the UK rail/tube boards), so unlike the Odense DK Bus board's 3-way split there's no
// benefit to fetching more than fit that display - 9 keeps the rotation from growing unwieldy long.
// This only limits what's actually requested via the API's own maxJourneys param (see
// rejseplanenClient::fetchDepartures()), not MAXBOARDSERVICES/service[] storage itself, which stays
// at 24 for the Odense bus board's sake.
#define DKRAIL_LETBANE_MAX_SERVICES 9

#define ODENSE_ST_ID "8600512"         // see odenseBusLoop() for what this gates

#define SCREENSAVERINTERVAL 8000      // How often the screen is changed in sleep mode (ms - 8 seconds)
#define DATAUPDATEINTERVAL 90000      // How often we fetch departure data (ms - 1.5 mins) - "default" option
#define FASTDATAUPDATEINTERVAL 45000  // How often we fetch departure data (ms - 45 secs) - "fast" option
#define RSSUPDATEINTERVAL 600000      // How often to refresh the RSS feed (ms - 10 mins)
#define WEATHERUPDATEINTERVAL 1200000 // How often to update the weather forecast (ms - 20 mins)

// Reusable data transfer structures
rdiStation xfrStation;
stnMessages xfrMessages;
sharedBufferSpace jsonKeyBuffer;

// Station Data (shared)
rdStation station;
// Station Messages (shared)
stnMessages messages;

// Data transfer clients
rejseplanenClient rejseplanenData(&xfrStation,&xfrMessages,&jsonKeyBuffer);
// Swedish boards (Trafiklab). Created on the heap the first time a Swedish mode is used rather than as a global:
// static RAM on this board is so tight that even this small client's buffers (~1.2KB) overflowed the linker's
// DRAM segment, and a board that never uses a Swedish mode shouldn't pay for it at all. It shares the fetch
// result buffers above - only one mode fetches at a time. Created from loadSlot() (Core 1) when a Swedish
// location is loaded, or by the web picker; the publish is race-safe either way.
static trafiklabClient *trafiklabPtr = nullptr;
static trafiklabClient* tl() {
  static portMUX_TYPE tlMux = portMUX_INITIALIZER_UNLOCKED;
  if (trafiklabPtr) return trafiklabPtr;
  trafiklabClient *fresh = new (std::nothrow) trafiklabClient(&xfrStation,&xfrMessages,&jsonKeyBuffer);
  if (!fresh) return nullptr;
  bool lost = false;
  portENTER_CRITICAL(&tlMux);
  if (trafiklabPtr) lost = true; else trafiklabPtr = fresh;
  portEXIT_CRITICAL(&tlMux);
  if (lost) delete fresh;
  return trafiklabPtr;
}
weatherClient currentWeather(&jsonKeyBuffer);
rssClient rss(&jsonKeyBuffer);
github ghUpdate(&jsonKeyBuffer);

static char weatherMsg[MAXWEATHERSIZE];

// Bit and bobs
static unsigned long timer = 0;
static bool isSleeping = false;            // Is the screen sleeping (showing the "screensaver")
static bool sleepEnabled = true;           // Is overnight sleep enabled?
static bool forcedSleep = false;           // Is the system in manual sleep mode?
static bool forcedSleepByTap = false;      // ...turned on by a long/double tap action (a short tap then wakes it again)
static bool forcedAwake = false;           // Was the system woken by touch sensor?
static int stayAwakeSeconds = 300;         // How long to force stay awake since last tap
static bool sleepClock = true;             // Showing the clock in sleep mode?
static bool useNSEclockForSleep = false;   // Use the large NSE clock in "sleep" mode?
static byte longPressAction = 0;           // What a long tap does: 0 nothing, 1 full screen clock, 2 screen off/on
static byte doublePressAction = 0;         // What a double tap does (same choices)
static bool showClockNoServices = false;   // Show the NSE clock when no train services at location
static bool noServiceClockIsActive = false;// NSE clock is active due to no services at location
static bool NSEclockIsActive = false;      // Is the large NSE clock active
static bool softResetNeeded = false;       // Is a soft reset pending?
static bool manualUpdateCheck = false;     // Has the GUI requested a firmware update check
static bool showDataIcon = false;          // Show the data transfer indicator?
static bool updateIconVisible = false;     // Is the data update icon visible?
static bool dateEnabled = true;            // Showing the date on screen?
static bool weatherEnabled = false;        // Showing weather at station location. Requires an OpenWeatherMap API key.
static bool firmwareUpdates = true;        // Check for and install firmware updates automatically at boot?
static bool dailyUpdateCheck = false;      // Check for and install firmware updates at midnight?
static int sleepStarts = 1380;             // Time (minutes after midnight) at which the overnight sleep (screensaver) begins - 23:00
static int sleepEnds = 360;                // Time (minutes after midnight) at which the overnight sleep (screensaver) ends - 06:00
static int brightness = 50;                // Initial brightness level of the OLED screen (day time)
static int brightnessNight = 50;           // Night time brightness level of the OLED screen
static int dayTime = 480;                  // Time (minutes after midnight) at which day time begins - 08:00
static int nightTime = 1320;               // Time (minutes after midnight) at which night time begins - 22:00
static bool isNightTime = false;           // Is it night time now?
static int maxTogServices = DKRAIL_LETBANE_MAX_SERVICES; // Tog board: how many departures to fetch and rotate through (3-9)
static unsigned long lastWiFiReconnect=0;  // Last WiFi reconnection time (millis)
static bool firstLoad = true;              // Are we loading for the first time (no station config)?
static int prevProgressBarPosition=0;      // Used for progress bar smooth animation
static int startupProgressPercent;         // Initialisation progress
static bool wifiConnected = false;         // Connected to WiFi?
volatile unsigned long nextDataUpdate = 0; // Next National Rail update time (millis)
volatile unsigned long lastFetchOkMillis = 0; // When the last SUCCESSFUL board fetch finished - set by the fetch task itself,
                                              // so it's true even while the result is still waiting to be applied
static int dataLoadSuccess = 0;            // Count of successful data downloads
static int dataLoadFailure = 0;            // Count of failed data downloads
static unsigned long lastLoadFailure = 0;  // When the last failure occurred
static bool noDataLoaded = true;           // True if no data received for the location
// Last time the rail board ended up with nothing to show straight after a 'successful' load - kept so /info can
// say what happened. Count of departures loaded, count left after dropping already-departed repeats, and the
// fetch worker's own count at that moment.
static uint32_t emptyEventMillis = 0;
static uint8_t emptyEventLoaded = 0, emptyEventAfterDrop = 0, emptyEventWorker = 0;
static uint8_t noDataFailureStreak = 0;    // Consecutive failed loads while noDataLoaded - see showNoDataScreen()'s callers
static unsigned long lastDataLoadTime = 0; // Timestamp of last data load
static long apiRefreshRate = DATAUPDATEINTERVAL; // User selected refresh rate for National Rail API (90/45 secs)

// Monthly Rejseplanen request budget pacing - Rejseplanen's API exposes no usage/quota telemetry of
// its own (confirmed earlier this project via a live response header/field check), and this board's
// own default fetch cadence (960+/day just for the base departure-board fetch, before any calling-at
// overhead) can comfortably exceed a modest monthly quota well before the month is even half over.
// This self-tracks every actual Rejseplanen request (see rejseplanenClient's apiRequestCount) against
// a user-configured monthly budget, and - when enabled - stretches nextFetchDelay()'s interval over
// the course of the month so usage lands under budget at month-end instead of running out early and
// then going completely dark until it rolls over. Off by default (apiBudgetPacingEnabled=false) so an
// existing board's behaviour doesn't change until the user opts in and sets a real number.
// Small fields grouped together (bool + int16_t + int8_t = 4 bytes, no padding needed) ahead of the
// unsigned longs below, rather than interleaved with them - mixing sizes in declaration order left
// the compiler padding each small field back out to 4-byte alignment individually, costing several
// times what these fields actually need and tipping DRAM over budget by a handful of bytes.
static bool apiBudgetPacingEnabled = false;
static int16_t apiUsageYear = -1;                // -1 = not yet loaded from "/apiusage.json"/never initialised
static int8_t apiUsageMonth = -1;                // 0-11 (tm_mon convention), matched against timeinfo.tm_mon
static uint16_t apiMonthlyBudget = 25000;        // requests/month this board should stay under - capped
                                                  // at 65535 (uint16_t) by these two fields' size, which
                                                  // comfortably covers this project's actual numbers
                                                  // (a shared 50000/month split across 2 boards) with
                                                  // plenty of headroom even for a substantially higher
                                                  // quota later - DRAM here is tight enough that a plain
                                                  // unsigned long for a value that small isn't worth it.
static uint16_t apiUsageThisMonth = 0;           // requests counted so far in apiUsageYear/apiUsageMonth
static unsigned long apiUsageLastSeenCount = 0;  // last rejseplanenClient::getApiRequestCount() value seen,
                                                  // so only the DELTA since last check gets added below
static unsigned long apiUsageLastSaveMillis = 0; // throttles how often "/apiusage.json" is rewritten -
                                                  // see saveApiUsage()'s own comment on flash wear
// Bounds on the paced interval itself - pacing only ever stretches nextFetchDelay() longer than the
// user's own chosen apiRefreshRate (see nextFetchDelay()), never shorter, so MIN here is really just a
// sanity floor against a pathological budget/day-count producing something faster than that. MAX caps
// how stale the board is ever allowed to go even if the budget is nearly exhausted very early in the
// month - 15 minutes still shows a materially useful board, rather than pacing stretching towards the
// (mathematically "correct" but practically useless) hours-long interval a truly exhausted budget
// would otherwise compute.
#define MIN_PACED_INTERVAL_SEC 45
#define MAX_PACED_INTERVAL_SEC 900
static int dateWidth;                      // Width of the displayed date in pixels
static int dateDay;                        // Day of the month of displayed date
static bool noScrolling = false;           // Suppress all horizontal scrolling
static bool flipScreen = false;            // Rotate screen 180deg
static String timezone = "";               // custom (non UK) timezone for the clock
static bool hidePlatform = false;          // Hide platform numbers on Rail board?
static bool hideOrdinals = false;          // Hide service ordinals (2nd, 3rd, 4th etc.)
static bool showFullCalling = true;        // Wait for the "Calling at" list to finish scrolling before changing the primary service
static bool showFullMsgs = true;           // Wait for the current service message or RSS feed to finish scrolling before changing primary service
static bool showServiceMsgs = true;        // Show station and service messages (rail/tube)
static bool showTubeCurrentLocation=false; // Show the current location of the primary tube service
static int nrTimeOffset = 0;               // Offset minutes for Rail departures display
static int prevUpdateCheckDay;             // Day of the month the last daily firmware update check was made
static unsigned long fwUpdateCheckTimer=0; // Next time to check if the day has rolled over for firmware update check
static bool apiKeys = false;               // Does apikeys.json exist?
static bool touchEnabled = false;          // TTP223 Touch Sensor installed?
static bool enableScheduler = false;
static bool enableCarousel = false;
static int numCarouselSlots = 0;
static int currentCarouselSlot = 0;
static int numScheduleSlots = 0;
static int currentScheduleSlot = 0;
static unsigned long nextSchedulerCheck = 0;
static char hostname[33];                  // Network hostname (mDNS)
static char myUrl[24];                     // Stores the board's own url

// WiFi Manager status
static bool wifiConfigured = false;        // Has WiFi Manager used the captive portal

// Station Board Data
static char locationCode[13];              // CRS, Naptan or Atco code of active location
static char locationName[MAXLOCATIONSIZE]; // Station/Bus stop long name
static char locationFilter[MAXFILTERSIZE];
static char locationCleanFilter[MAXFILTERSIZE];
static float locationLat=0;
static float locationLon=0;
static bool dkRailIsSet = false;
static bool letbaneIsSet = false;
static bool dkBusIsSet = false;
static bool stogIsSet = false;
static bool metroIsSet = false;
static bool seMetroIsSet = false;          // Stockholm tunnelbana (Trafiklab) location configured
static uint16_t activeModesMask = 0xFFFF;  // config "activeModes": bit n set = board mode n takes part in the touch/button mode rotation
static bool schedulerActive = false;
static bool carouselActive = false;
static int activeSlotEventTime;
static int nextSlotEventTime;

static char callingStation[45] = "";       // Calling filter station friendly name
static int busDestX;                       // Variable margin for bus destination

static char trafiklabKey[41] = "";          // Trafiklab Realtime APIs key (Swedish modes)
static char rejseplanenKey[37] = "";        // Rejseplanen API 2.0 accessId
static char dkCallingStopId[8] = "";        // Rejseplanen stop id to filter DK Rail routes on (direction=)
static int dkProducts = 31;                 // Rejseplanen DK Rail product bitmask (IC+ICL+Re+Togbus+S-tog by default)

enum boardModes {
  MODE_LOADCONFIG = -1,
  MODE_NEXTMODE = -2,
  MODE_NEXTSCHEDULE = -3,
  MODE_DKRAIL = 3,
  MODE_LETBANE = 4,
  MODE_DKBUS = 5,
  MODE_STOG = 6,
  MODE_METRO = 7,
  MODE_SE_METRO = 8
};
boardModes boardMode = MODE_DKRAIL;

// Waking from sleep resumes whatever mode was showing when the board went to sleep. A tap of the touch
// sensor/button switches the live mode without saving it, and the config's "mode" is only whatever the web
// page last saved - reloading that on wake sent a board you had tapped back to Tog the evening before up as
// Tunnelbana (or whatever was selected at the last Save) the next morning. wakeMode carries the live mode
// across the config reload; resumeLiveMode makes loadSlot() keep it instead of re-reading "mode".
static boardModes wakeMode = MODE_LOADCONFIG;
static bool resumeLiveMode = false;

// The Copenhagen Metro board and the Stockholm tunnelbana board share the round line badge and the half-minute
// countdown; the Swedish board additionally uses Swedish text throughout.
static inline bool isMetroBoard() { return boardMode==MODE_METRO || boardMode==MODE_SE_METRO; }
static inline bool isSwedishBoard() { return boardMode==MODE_SE_METRO; }

// Animation
#define frameTimeRail 25
#define frameTimeTube 18
#define frameTimeBus 40
static int numMessages=0;
static int scrollStopsXpos = 0;
static int scrollStopsYpos = 0;
static int scrollStopsLength = 0;
static bool isScrollingStops = false;
static bool isShowingCalling = false;
static int currentMessage = 0;
static int prevMessage = 0;
static int prevScrollStopsLength = 0;
static long delayMs;
static char line2[5+MAXBOARDMESSAGES][MAXCALLINGSIZE+12];
static int msgLine;
static int msgWidth;
static int msgMargin;

// Line 3 (additional services)
static int line3Service = 0;
static int scrollServiceYpos = 0;
static bool isScrollingService = false;
static int prevService = 0;
static bool isShowingVia=false;

// "Train departed" animation on the primary line - see the trigger block in departureBoardLoop()
// for how "departed" is inferred (there's no such field in the data itself).
static bool trainDepartedAnimating = false;
static int trainDepartedXpos = 0;
static unsigned long trainDepartedMoveTime = 0; // millis() timestamp the icon starts sliding at, after resting in place
static char trainDepartedFingerprint[320] = ""; // identifies the departure that last played the
  // animation (sTime+destination+serviceID - serviceID is Rejseplanen's own unique id for this
  // specific journey, included because sTime+destination alone can coincidentally match a genuinely
  // different service - e.g. a shared round time and a common hub like København H), so it only
  // plays once per departure rather than every frame while it lingers as service[0]. Sized to fit
  // sTime+destination+serviceID (up to MAXJOURNEYREFSIZE) comfortably without truncating.
static unsigned long serviceTimer=0;
static unsigned long viaTimer=0;
static unsigned long letbaneBlinkTimer=0;
static bool showingMessage = false;

// TfL/bus specific animation
static int scrollPrimaryYpos = 0;
static bool isScrollingPrimary = false;
static bool attributionScrolled = false;

// Ping-pong destination scrolling (rail board): a destination too long to fit its column slides
// left/right to reveal the full name over time, instead of being truncated with "...". One state
// per row position that can show a destination, so each animates/resets independently.
struct destScrollState {
  char text[MAXLOCATIONSIZE] = "";  // destination currently being tracked, to detect content changes
  int offset = 0;                   // current pixel offset, 0 (showing the start) down to -maxOffset (showing the end)
  int8_t direction = -1;            // -1 = scrolling left to reveal the end, 1 = scrolling back to the start
  unsigned long nextStep = 0;       // millis() timestamp of the next allowed pixel step or direction change
  bool active = false;              // true while the current text doesn't fit and needs animating
};
static destScrollState primaryDestScroll;   // LINE1 - the primary (1st) departure's destination
static destScrollState primaryViaScroll;    // LINE1 - the primary (1st) departure's "via" text (see drawPrimaryService())
static destScrollState line2DestScroll;     // LINE2 - the static 2nd departure (noScrolling mode only)
static destScrollState line3DestScroll;     // LINE3 - the rotating "other departures" slot

// Odense St. bus board special case (see odenseBusLoop()): Rejseplanen's stop id 8600512 combines
// several physically distinct bus terminal areas under one departureBoard query, distinguished only
// by each departure's stop field (captured as service[].stopArea). Rather than one merged rotating
// list, this shows one fixed line per area, each rotating independently through its own filtered
// departures - only active for boardMode==MODE_DKBUS at this exact stop id (ODENSE_ST_ID); every
// other DK Bus configuration (any other stop) uses the normal busDeparturesLoop()/
// drawBusDeparturesBoard() above, completely untouched.
static const char* const odenseGroupPrefix[3] = {"OBC Nord","OBC Syd","Ejlskovsgade"};
static const char* const odenseGroupLabel[3] = {"OBC N","OBC S","Ejlskovsgade"};  // abbreviated form shown on each line itself (see drawOdenseGroupServiceAt())
static const int odenseGroupY[3] = {ULINE1,ULINE2,ULINE3};
static int odenseGroupIndex[3] = {0,0,0};       // which match within each group's filtered list is shown
static unsigned long odenseGroupTimer[3] = {0,0,0};
static destScrollState odenseGroupDestScroll[3];
// Scroll-in transition (mirrors line3Service/scrollServiceYpos/isScrollingService in
// departureBoardLoop(), applied independently per group line - see odenseBusLoop()).
static int odensePrevIndex[3] = {0,0,0};
static int odenseScrollYpos[3] = {0,0,0};
static bool odenseIsScrolling[3] = {false,false,false};

static char displayedTime[9] = "";        // The currently displayed time
static char currentTime[9] = "";          // The current time (keep updated in loop)
static unsigned long lastTimeUpdate = 0;
static unsigned long refreshTimer = 0;

// Weather Stuff
static unsigned long nextWeatherUpdate = 0;            // When the next weather update is due
static char openWeatherMapApiKey[33] = "";             // If no OWM API key is provided, we use Open-Meteo weather data

// RSS Client
static bool rssEnabled = false;                        // Add RSS feed to the messages
static bool rssPriority = false;                       // Prioritise RSS feed
static unsigned long nextRssUpdate = 0;                // When the next RSS update is due
static String rssURL;                                  // RSS URL to use
static String rssName;                                 // Name of feed for atrribution
static char rssMessage[MAXMESSAGESIZE] = "";           // Holds the current, formatted, RSS message


// Optional TTP223 touch sensor / push button
touchSensor button(GPIO_NUM_34);

// FreeRTOS Task Handle and Status Flags
TaskHandle_t fetchTaskHandle = NULL;
volatile bool fetchComplete = false;
volatile bool fetchInProgress = false;
volatile bool rssFetchComplete = false;
volatile bool weatherFetchComplete = false;
volatile int lastUpdateResult = UPD_SUCCESS;
volatile int lastWeatherUpdateResult = UPD_SUCCESS;
volatile int lastRssUpdateResult = UPD_SUCCESS;

enum fetchModes {
  FETCH_BOARD = 0,
  FETCH_WEATHER = 1,
  FETCH_RSS = 2
};
fetchModes fetchMode = FETCH_BOARD;

/*
 * Graphics helper functions for OLED panel
*/
void blankArea(int x, int y, int w, int h) {
  u8g2.setDrawColor(0);
  u8g2.drawBox(x,y,w,h);
  u8g2.setDrawColor(1);
}

int getStringWidth(const char *message) {
  return u8g2.getStrWidth(message);
}

// The custom hand-built pixel fonts (NatRailSmall9/NatRailTall12/Underground10) only cover ASCII,
// so Danish station/destination names need glyphs for æ/ø/å/Æ/Ø/Å (Latin-1 0xE6/0xF8/0xE5/0xC6/
// 0xD8/0xC5) that don't exist in them. There's no source file to regenerate those custom fonts
// from, and no way to preview a hand-drawn glyph here, so rather than swap the whole typeface
// (which looked/felt wrong, and also meant every blankArea() height sized for the original font
// no longer matched, leaving ghost pixel rows behind on redraw), these two helpers instead draw
// using the CURRENT/ORIGINAL font throughout, and only borrow the accented letter's glyph from a
// same-height stock U8g2 "_tf" font (which does have full Latin-1 coverage) for that one
// character, switching straight back afterwards. Text with no accented characters (i.e. all UK
// content) draws identically to plain drawStr()/getStrWidth() - this is a no-op passthrough.
//
// Also covers Swedish ä/Ä/ö/Ö (Latin-1 0xE4/0xC4/0xF6/0xD6) - some Swedish trains (SJ/Snälltåg)
// run through Danish stations, so their names/destinations can carry these too. å/Å are already
// covered above (shared with Danish); ä/ö are the two genuinely Swedish-only ones.
//
// German ü/Ü/ß and every other Latin-1 letter (é, è, ñ, ç, ...) are covered the same way: the stock
// "_tf" donor fonts carry the full Latin-1 set, so anything from 0xC0 up is borrowed from them - this
// used to list only the Danish/Swedish letters one by one, so a German or French name lost its
// accented letters. And the 18 Czech/Slovak caron letters (č ď ě ň ř š ť ů ž and capitals), which don't
// exist in Latin-1 at all, are stored as private codes 14..31 (see boardText.h) and borrowed from an
// extended "_te" donor, drawn by Unicode code point - see accentDonorFor() below.
static bool isDanishAccentByte(unsigned char c) {
  return c >= 0xC0 || boardExtCodepointFor(c) != 0;
}

// The donor font to borrow a Czech/Slovak letter from, given the Latin-1 donor the caller passed (which
// is picked to match the row's own font - see the callers). Neither of those "_tf" fonts has the
// extended range, so each is paired with its closest extended sibling:
//  - u8g2_font_6x10_tf -> u8g2_font_IPAandRUSLCD_te: the same glyph shapes and 6px advance for ordinary
//    letters (measured: identical 5x7 capitals), plus the caron letters at no more than 8px tall - the
//    same height as the Å/Ö the small rows already show, so they fit the same clip windows. (The
//    obvious pick, u8g2_font_6x12_te, has 10px-tall capital carons that those windows cut off.)
//  - u8g2_font_6x13_tf (and the bold badge font, which never carries these) -> u8g2_font_6x13_te.
static const uint8_t* accentDonorFor(const uint8_t *latin1Donor, unsigned char code) {
  if (boardExtCodepointFor(code) == 0) return latin1Donor;
  if (latin1Donor == u8g2_font_6x10_tf) return u8g2_font_IPAandRUSLCD_te;
  return u8g2_font_6x13_te;
}

// Rejseplanen API text (destination/via/stopArea/calling-point names) already arrives converted to
// this single-byte Latin-1 form - see rejseplanenClient::convertDanishToLatin1() and its comment.
// But a station's *friendly name* for the Danish modes (e.g. "dkName"/"letbaneName"/"stogName") is
// typed by hand into the web config form, which submits as UTF-8 - so "København" arrives here as
// the two-byte UTF-8 sequence 0xC3 0xA6/0xB8/... rather than the single Latin-1 byte
// isDanishAccentByte() checks for, and the header silently dropped those letters. Same conversion as
// the client's, just a free-standing copy since that one is a private class method. Idempotent - a
// string with no UTF-8 lead bytes (e.g. one already Latin-1, or plain ASCII) passes through unchanged.
static void convertDanishToLatin1(char* input, size_t maxLen) {
  convertUtf8ToBoardText(input, maxLen);   // see boardText.h - also German ü/ß and Czech/Slovak letters
}

// u8g2 internals not exposed via the public U8g2lib.h/u8g2.h API, needed below to read a specific
// glyph's own encoded height/y-offset. u8g2_GetGlyphWidth() (the only public per-glyph accessor)
// decodes and then silently discards exactly this y-offset value - see its source in u8g2_font.c.
// These three are not declared `static` in u8g2_font.c, so they're externally linkable even though
// no header exposes them.
extern "C" {
  const uint8_t *u8g2_font_get_glyph_data(u8g2_t *u8g2, uint16_t encoding);
  uint8_t u8g2_font_decode_get_unsigned_bits(u8g2_font_decode_t *f, uint8_t cnt);
  int8_t u8g2_font_decode_get_signed_bits(u8g2_font_decode_t *f, uint8_t cnt);
}

// Decodes just the y-offset header field for one glyph of the CURRENTLY active font. u8g2 positions
// a glyph's BOTTOM edge (its baseline-anchored resting point - what matters for lining up with
// neighbouring characters) at "y_input + vref - y_offset": note that's independent of the glyph's
// height, which only controls how far it extends upward from that bottom edge, not where the
// bottom itself sits (see u8g2_font_decode_glyph() in u8g2_font.c: "target_y -= height+y_offset",
// and target_y+height is therefore just "y_input + vref - y_offset" with height cancelled out).
// That's why this only needs y-offset, not height - an earlier version of this fix also factored in
// height, which happened to work for æøÆØ (same height as their font's other letters) but pulled
// å/Å down, since their ring diacritic makes them taller than a plain a/A without actually needing
// to sit any lower. Uses a local decode_t so it can't disturb any decode u8g2 itself has in progress.
static bool getGlyphYOffset(u8g2_t *u, uint16_t encoding, int8_t *outYOffset) {
  const uint8_t *glyphData = u8g2_font_get_glyph_data(u, encoding);
  if (!glyphData) return false;
  u8g2_font_decode_t decode;
  decode.decode_ptr = glyphData;
  decode.decode_bit_pos = 0;
  u8g2_font_decode_get_unsigned_bits(&decode, u->font_info.bits_per_char_width);  // glyph width, unused here
  u8g2_font_decode_get_unsigned_bits(&decode, u->font_info.bits_per_char_height); // glyph height, unused here (see above)
  u8g2_font_decode_get_signed_bits(&decode, u->font_info.bits_per_char_x);        // x offset, unused here
  *outYOffset = u8g2_font_decode_get_signed_bits(&decode, u->font_info.bits_per_char_y);
  return true;
}

int drawMixedStr(int x, int y, const char *text, const uint8_t *accentFont) {
  // The board runs in setFontPosTop()+setFontRefHeightAll() mode, which recalculates u8g2's
  // internal vertical reference point (font_ref_ascent) from the ACTIVE font's own metadata every
  // time setFont() is called - u8g2_SetFont() -> u8g2_UpdateRefHeight() does this automatically.
  // Swapping to the accent font mid-string and back therefore shifts that one character by however
  // much the two fonts' reference ascents differ. That's the FIRST correction below (yShift).
  //
  // But each individual glyph *also* carries its own encoded height/y-offset, applied on top of
  // that font-level reference (see u8g2_font_decode_glyph() in u8g2_font.c: "target_y -= h+y").
  // These per-glyph values are not uniform even within one font - e.g. u8g2_font_6x13_tf's 'ø' has
  // a different (height, y-offset) than its 'æ' - and the custom board fonts happen to encode a
  // uniform +2 y-offset baked into every one of their own glyphs, which the stock accent fonts
  // don't share. The font-level correction alone can't account for this: it was leaving specific
  // accented letters (most visibly ø/Ø) sitting visibly low even once the font-level reference
  // matched. The SECOND correction below reads the exact (height, y-offset) u8g2 will use for the
  // specific accent character being drawn, compares it against a same-case reference letter (o/O)
  // in the base font, and adds the difference - reproducing exactly what u8g2 would do if the base
  // font itself had a glyph for this character.
  u8g2_t *u = u8g2.getU8g2();
  const uint8_t *baseFont = u->font;
  int8_t baseAscent = u8g2_GetFontAscent(u);
  int cursorX = x;
  char buf[2] = {0,0};
  for (const char *p = text; *p; p++) {
    unsigned char c = (unsigned char)*p;
    buf[0] = (char)c;
    bool isAccent = isDanishAccentByte(c);
    if (isAccent) {
      // A Czech/Slovak letter (private code 14..31) is drawn by its real Unicode code point from an
      // extended donor font; every other accent is a Latin-1 byte, drawn exactly as before.
      uint16_t ext = boardExtCodepointFor(c);
      uint16_t glyph = ext ? ext : c;
      bool isUpper = ext ? boardExtIsUpper(c) : (c < 0xE0); // Æ/Ø/Å are 0xC6/0xD8/0xC5, æ/ø/å are 0xE6/0xF8/0xE5
      uint16_t refChar = isUpper ? 'O' : 'o';
      int8_t baseYoff=0;
      bool haveBaseMetrics = getGlyphYOffset(u, refChar, &baseYoff);
      u8g2.setFont(accentDonorFor(accentFont, c));
      int yShift = baseAscent - u8g2_GetFontAscent(u);
      int8_t accentYoff=0;
      if (haveBaseMetrics && getGlyphYOffset(u, glyph, &accentYoff)) {
        yShift += accentYoff - baseYoff;
      }
      cursorX += ext ? u8g2.drawGlyph(cursorX, y+yShift, ext) : u8g2.drawStr(cursorX, y+yShift, buf);
      u8g2.setFont(baseFont);
    } else {
      cursorX += u8g2.drawStr(cursorX, y, buf);
    }
  }
  return cursorX - x;
}

int getMixedStringWidth(const char *text, const uint8_t *accentFont) {
  // NB: deliberately NOT u8g2.getStrWidth() per character. u8g2_string_width() (which that calls)
  // sums each glyph's *advance* width (delta_x) except the last character of the string, which it
  // measures "tight" (actual glyph pixel width instead of delta_x, to avoid counting trailing
  // letter-spacing past the true last character). Calling getStrWidth() on a series of one-character
  // strings makes EVERY character get that tight treatment, understating the total width versus
  // what drawMixedStr() actually draws (which sums the full advance width for every glyph, same as
  // a single whole-string drawStr() call would) - the gap compounds with string length and was
  // letting right-aligned text (e.g. the header date) run off the edge of the screen.
  // u8g2_GetGlyphWidth() returns that same advance/delta_x value directly, so use it instead.
  u8g2_t *u = u8g2.getU8g2();
  const uint8_t *baseFont = u->font;
  int width = 0;
  for (const char *p = text; *p; p++) {
    unsigned char c = (unsigned char)*p;
    bool isAccent = isDanishAccentByte(c);
    if (isAccent) u8g2.setFont(accentDonorFor(accentFont, c));
    uint16_t ext = boardExtCodepointFor(c);
    width += u8g2_GetGlyphWidth(u, ext ? ext : c);
    if (isAccent) u8g2.setFont(baseFont);
  }
  return width;
}

// Set true around the two per-frame draw calls in a slide-in transition (departureBoardLoop()'s
// isScrollingService block, and the Odense per-group equivalent) - see drawScrollingDestination().
static bool suppressDestScrolling = false;

// Draws 'text' truncated with "..." if it doesn't fit width - no clip window, no animation state.
// Used directly by drawScrollingDestination() when suppressDestScrolling is set, and matches
// exactly how destinations were drawn before the ping-pong scroller existed.
void drawTruncatedDestination(const char *text, int x, int y, int width, const uint8_t *accentFont) {
  char buff[MAXLOCATIONSIZE+5];
  strlcpy(buff,text,sizeof(buff));
  if (getMixedStringWidth(buff,accentFont) > width) {
    int i = strlen(buff);
    while (getMixedStringWidth(buff,accentFont) > width-5 && i) buff[i--] = '\0';
    if (i && buff[strlen(buff)-1]==' ') buff[strlen(buff)-1] = '\0';
    strcat(buff,"...");
  }
  drawMixedStr(x,y,buff,accentFont);
}

// Draws a destination name inside the box [x, x+width) at baseline y, clipped vertically to
// [clipTop, clipBottom) - pass the row's own actual bounds (matching exactly what the caller's own
// blankArea() clears), not a margin guessed from the font size: a earlier version derived the clip
// from "y minus an assumed row height" plus a small fixed margin, which for the primary line's
// combination of font/baseline shrank the effective window to just a few pixels tall, cutting off
// most of every character rather than fixing the one glyph (Ø) it was meant to contain. If it fits,
// drawn once, statically. If not, ping-pong scrolled left then right (instead of truncated with
// "...") so the full name is eventually revealed, pausing briefly at each end for readability.
// 'state' persists the animation across calls (one call per redraw of the row, gated by
// state.nextStep so it doesn't require the caller to do its own timing) - pass the same state
// struct every time this exact row position is redrawn, and a different one per distinct row so
// their animations don't clash.
//
// While suppressDestScrolling is set (mid slide-in transition - see that flag's comment), this
// falls back to plain truncation and never touches u8g2's clip window at all. Two clip windows
// each trying to bound part of the same row (this function's own X-bound, and the transition's
// Y-bound around both its draws) turned out to fight each other no matter how carefully nested/
// restored - simplest fix is to just not have two in play at once: during a transition, the
// transition's own single outer clip window is the only one active, unmodified and untouched by
// this function, exactly as it worked before ping-pong scrolling was added.
void drawScrollingDestination(destScrollState &state, const char *text, int x, int y, int width, const uint8_t *accentFont, int clipTop, int clipBottom) {
  if (suppressDestScrolling) {
    drawTruncatedDestination(text,x,y,width,accentFont);
    return;
  }
  if (strcmp(state.text, text) != 0) {
    // Destination changed since we last drew this row - (re)start the animation from the beginning.
    strlcpy(state.text, text, sizeof(state.text));
    state.offset = 0;
    state.direction = -1;
    state.nextStep = millis() + 1200; // pause showing the start before the first scroll begins
  }
  int textWidth = getMixedStringWidth(text, accentFont);
  state.active = textWidth > width;
  if (!state.active) {
    drawMixedStr(x, y, text, accentFont);
    return;
  }
  int maxOffset = -(textWidth - width);
  if (millis() >= state.nextStep) {
    state.offset += state.direction;
    if (state.offset <= maxOffset) {
      state.offset = maxOffset;
      state.direction = 1;
      state.nextStep = millis() + 1200; // pause at the end before scrolling back
    } else if (state.offset >= 0) {
      state.offset = 0;
      state.direction = -1;
      state.nextStep = millis() + 1200; // pause at the start before scrolling again
    } else {
      state.nextStep = millis() + 25; // ~40px/sec while actively scrolling
    }
  }
  u8g2.setClipWindow(x,clipTop,x+width,clipBottom);
  drawMixedStr(x+state.offset, y, text, accentFont);
  u8g2.setMaxClipWindow();
}

// Danish modes are always drawn in the original custom fonts now - only the accented letters get
// substituted, via drawMixedStr()/getMixedStringWidth() at the specific call sites that render
// free-text station/destination/calling names (never the fixed UI labels, ordinals or times).
void setSmallFont() {
  u8g2.setFont(NatRailSmall9);
}
void setTallFont() {
  u8g2.setFont(NatRailTall12);
}
// The Letbane board's text font - see LETBANE_FONT. Only the Letbane board calls this.
void setTubeFont() {
  u8g2.setFont(LETBANE_FONT);
}
void setHeaderFont() {
  u8g2.setFont(NatRailSmall9);
}

void drawTruncatedText(const char *message, int line, int x) {
  char buff[strlen(message)+4];
  int maxWidth = SCREEN_WIDTH - 6 - x;
  strcpy(buff,message);
  int i = strlen(buff);
  while (u8g2.getStrWidth(buff)>maxWidth && i) buff[i--] = '\0';
  strcat(buff,"...");
  u8g2.drawStr(x,line,buff);
}

void drawTruncatedMixedText(const char *message, int line, int x, const uint8_t *accentFont) {
  char buff[strlen(message)+4];
  int maxWidth = SCREEN_WIDTH - 6 - x;
  strcpy(buff,message);
  int i = strlen(buff);
  while (getMixedStringWidth(buff,accentFont)>maxWidth && i) buff[i--] = '\0';
  strcat(buff,"...");
  drawMixedStr(x,line,buff,accentFont);
}

void centreText(const char *message, int line, int margin=0, int maxWidth = SCREEN_WIDTH) {
  int width = u8g2.getStrWidth(message);
  if (width<=maxWidth) u8g2.drawStr(((maxWidth-width)/2)+margin,line,message);
  else drawTruncatedText(message,line,0);
}

// Same as centreText(), but for messages that may contain Danish accented characters (the
// "Stopper ved"/calling-points list, origin-service messages) - substitutes those specific
// glyphs from accentFont via drawMixedStr()/getMixedStringWidth() rather than the whole message.
void centreMixedText(const char *message, int line, const uint8_t *accentFont, int margin=0, int maxWidth = SCREEN_WIDTH) {
  int width = getMixedStringWidth(message,accentFont);
  if (width<=maxWidth) drawMixedStr(((maxWidth-width)/2)+margin,line,message,accentFont);
  else {
    char buff[strlen(message)+4];
    int truncMaxWidth = SCREEN_WIDTH - 6;
    strcpy(buff,message);
    int i = strlen(buff);
    while (getMixedStringWidth(buff,accentFont)>truncMaxWidth && i) buff[i--] = '\0';
    strcat(buff,"...");
    drawMixedStr(0,line,buff,accentFont);
  }
}

void drawProgressBar(int percent) {
  int newPosition = (percent*190)/100;
  u8g2.drawFrame(32,36,192,12);
  if (prevProgressBarPosition>newPosition) {
    for (int i=prevProgressBarPosition;i>=newPosition;i--) {
      u8g2.setDrawColor(0);
      u8g2.drawBox(33,37,190,10);
      u8g2.setDrawColor(1);
      u8g2.drawBox(33,37,i,10);
      u8g2.updateDisplayArea(0,3,32,3);
      delay(5);
    }
  } else {
    for (int i=prevProgressBarPosition;i<=newPosition;i++) {
      u8g2.setDrawColor(0);
      u8g2.drawBox(33,37,190,10);
      u8g2.setDrawColor(1);
      u8g2.drawBox(33,37,i,10);
      u8g2.updateDisplayArea(0,3,32,3);
      delay(5);
    }
  }
  prevProgressBarPosition=newPosition;
}

void progressBar(const char *text, int percent) {
  u8g2.setFont(NatRailSmall9);
  blankArea(0,24,256,25);
  centreText(text,24);
  drawProgressBar(percent);
}

// Minor is always shown as two digits (2.01, 2.02, ... 2.10, ...) rather than a bare integer, so a
// small fix bumps the number by a small-looking step instead of jumping straight from 2.0 to 2.1.
String firmwareVersionString() {
  char buf[8];
  sprintf(buf,"%d.%02d",VERSION_MAJOR,VERSION_MINOR);
  return String(buf);
}

void drawFirmware() {
  char firmware[16];
  sprintf(firmware,"v%s",firmwareVersionString().c_str());
   u8g2.drawStr(0,53,firmware);
}

void drawStartupHeading() {
  u8g2.setFont(NatRailTall12);
  centreText("Danske afgangstavler",0);
  u8g2.setFont(NatRailSmall9);
  drawFirmware();
}

void drawStationHeader(const char *stopName, const char *callingStopName, const char *platFilter, const int timeOffset) {

  // Clear the top line
  if (boardMode == MODE_LETBANE || boardMode == MODE_DKBUS) {
    blankArea(0,ULINE0,256,ULINE1-1);
  } else {
    blankArea(0,LINE0,256,LINE1-1);
  }

  setHeaderFont();
  char boardTitle[95];
  strlcpy(boardTitle,stopName,sizeof(boardTitle));
  if (timeOffset || platFilter[0] || callingStopName[0]) strlcat(boardTitle," ",sizeof(boardTitle));

  if (timeOffset) {
    char offset[9];
    sprintf(offset,"\x8F%+dm ",timeOffset);
    strlcat(boardTitle,offset,sizeof(boardTitle));
  }
  if (platFilter[0]) {
    strlcat(boardTitle,"\x8D",sizeof(boardTitle));
    strlcat(boardTitle,platFilter,sizeof(boardTitle));
    strlcat(boardTitle," ",sizeof(boardTitle));
  }
  if (callingStopName[0]) {
    strlcat(boardTitle,"(\x81",sizeof(boardTitle));
    strlcat(boardTitle,callingStopName,sizeof(boardTitle));
    strlcat(boardTitle,")",sizeof(boardTitle));
  }

  int titleOffset = 0;
  if (schedulerActive || carouselActive) titleOffset = 13;
  const uint8_t *accentFont = u8g2_font_6x10_tf; // matches setHeaderFont()'s NatRailSmall9
  int boardTitleWidth = getMixedStringWidth(boardTitle,accentFont);

  if (dateEnabled) {
    int const dateY=55;
    // Get the date
    char sysTime[29];
    sprintf(sysTime,"%s %02d %s",dkWeekdayShort[timeinfo.tm_wday],timeinfo.tm_mday,dkMonthShort[timeinfo.tm_mon]);
    dateWidth = getMixedStringWidth(sysTime,accentFont);
    dateDay = timeinfo.tm_mday;
    if (callingStopName[0] || boardTitleWidth+dateWidth+10+titleOffset>=SCREEN_WIDTH) {
      blankArea(SCREEN_WIDTH-70,dateY,70,SCREEN_HEIGHT-dateY);
      drawMixedStr(SCREEN_WIDTH-dateWidth,dateY-1,sysTime,accentFont); // Date bottom right
      if (boardTitleWidth+titleOffset < SCREEN_WIDTH) centreMixedText(boardTitle,LINE0-1,accentFont);
      else drawTruncatedMixedText(boardTitle,LINE0-1,titleOffset,accentFont);
    } else {
      drawMixedStr(SCREEN_WIDTH-dateWidth,LINE0-1,sysTime,accentFont); // right-aligned date top
      if ((SCREEN_WIDTH-boardTitleWidth)/2 < dateWidth+8) {
        // station name left aligned
        drawMixedStr(titleOffset,LINE0-1,boardTitle,accentFont);
      } else {
        centreMixedText(boardTitle,LINE0-1,accentFont);
      }
    }
  } else {
    if (boardTitleWidth+titleOffset < SCREEN_WIDTH) centreMixedText(boardTitle,LINE0-1,accentFont);
    else drawTruncatedMixedText(boardTitle,LINE0-1,titleOffset,accentFont);
  }

  if (titleOffset) u8g2.drawStr(0,LINE0-1,schedulerActive?"\x87":"\x88");
}

// Draw a 7-segment digit at x,y with height h
void draw7Segment8(int x, int y, int h, char digit) {
    int w = (h * 7) / 10;    // Width is 70% of height
    int t = (h * 15) / 100;  // Thickness of the segments

    // Calculate uniform gap sizing between segments
    int g = (h >= 40) ? (h / 40) : 1;
    int half_h = h / 2;
    int gh1 = g / 2;
    int gh2 = g - gh1;

    // Helper lambda to draw a filled quadrilateral using two triangles.
    auto drawQuad = [&](int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3) {
        u8g2.drawTriangle(x0, y0, x1, y1, x2, y2);
        u8g2.drawTriangle(x0, y0, x2, y2, x3, y3);
    };

    // Top Segment
    if (strchr("02356789",digit) != nullptr)
        drawQuad(x + g, y,
             x + w - g, y,
             x + w - t - g, y + t,
             x + t + g, y + t);

    // Top-Right Segment
    if (strchr("01234789",digit) != nullptr)
      drawQuad(x + w, y + g,
             x + w, y + half_h - gh1,
             x + w - t, y + half_h - gh1,
             x + w - t, y + t + g);

    // Bottom-Right Segment
    if (strchr("013456789",digit) != nullptr)
      drawQuad(x + w, y + half_h + gh2,
             x + w, y + h - g,
             x + w - t, y + h - t - g,
             x + w - t, y + half_h + gh2);

    // Bottom Segment
    if (strchr("0235689",digit) != nullptr)
      drawQuad(x + g, y + h,
             x + w - g, y + h,
             x + w - t - g, y + h - t,
             x + t + g, y + h - t);

    // Bottom-Left Segment
    if (strchr("0268",digit) != nullptr)
      drawQuad(x, y + half_h + gh2,
             x + t, y + half_h + gh2,
             x + t, y + h - t - g,
             x, y + h - g);

    // Top-Left Segment
    if (strchr("045689",digit) != nullptr)
      drawQuad(x, y + g,
             x + t, y + t + g,
             x + t, y + half_h - gh1,
             x, y + half_h - gh1);

    // Middle Segment
    if (strchr("2345689",digit) != nullptr)
      drawQuad(x + t + g, y + half_h - t / 2,
             x + w - t - g, y + half_h - t / 2,
             x + w - t - g, y + half_h + t / 2,
             x + t + g, y + half_h + t / 2);
}

// Draws the full screen, Network SouthEast style clock
void drawNSEclock(bool fullDraw = true) {
  char clockdigits[7];
  int top;
  sprintf(clockdigits,"%02d%02d%02d",timeinfo.tm_hour,timeinfo.tm_min,timeinfo.tm_sec);

  if (fullDraw) {
    u8g2.clearBuffer();
    top = 11;
  } else {
    top = 6;
    blankArea(8,top,248,41);
  }
  draw7Segment8(8,top,41,clockdigits[0]);
  draw7Segment8(50,top,41,clockdigits[1]);
  draw7Segment8(109,top,41,clockdigits[2]);
  draw7Segment8(151,top,41,clockdigits[3]);
  draw7Segment8(202,top+11,30,clockdigits[4]);
  draw7Segment8(229,top+11,30,clockdigits[5]);
  u8g2.drawFilledEllipse(190,top+21,4,4);
  u8g2.drawFilledEllipse(93,top+10,4,4);
  u8g2.drawFilledEllipse(93,top+30,4,4);

  if (fullDraw) u8g2.sendBuffer(); else u8g2.updateDisplayArea(1,0,31,6);
}

// Draw the NR clock (if the time has changed)
void drawCurrentTime() {
  char timeSeg[7];

  if (strcmp(displayedTime,currentTime)) {
    if (noServiceClockIsActive) drawNSEclock(false);
    else {
      u8g2.setFont(NatRailClockLarge9);
      blankArea(96,LINE4,64,SCREEN_HEIGHT-LINE4);
      strlcpy(timeSeg,currentTime,7);
      u8g2.drawStr(96,LINE4-1,timeSeg);
      u8g2.setFont(NatRailClockSmall7);
      strcpy(timeSeg,currentTime+6);
      u8g2.drawStr(144,LINE4+1,timeSeg);
      u8g2.setFont(NatRailSmall9);
      u8g2.updateDisplayArea(12,6,8,2);
      strcpy(displayedTime,currentTime);
      if (dateEnabled && timeinfo.tm_mday!=dateDay) {
        // Need to update the date on screen
        drawStationHeader(station.location,callingStation,locationFilter,nrTimeOffset);
        u8g2.sendBuffer();  // Just refresh on new date
      }
    }
  }
}

// Screensaver Screen
void drawSleepingScreen() {
  char sysTime[8];
  char sysDate[29];

  u8g2.setContrast(DIMMED_BRIGHTNESS);
  u8g2.clearBuffer();
  if (sleepClock) {
    sprintf(sysTime,"%02d:%02d",timeinfo.tm_hour,timeinfo.tm_min);
    sprintf(sysDate,"%d. %s %d",timeinfo.tm_mday,dkMonthLong[timeinfo.tm_mon],timeinfo.tm_year+1900);

    // Measure sysDate with the font it's actually drawn in (NatRailSmall9, set below) rather than
    // whatever font happened to be active beforehand - otherwise the random x position is sized
    // for the wrong (narrower) font metrics and long date strings (e.g. Danish full month names)
    // can run off the right edge of the screen.
    u8g2.setFont(NatRailSmall9);
    int dateWidth = getStringWidth(sysDate);
    int offset = (dateWidth-44)/2;
    u8g2.setFont(NatRailClockLarge9);
    int y = random(39);
    int x = random(SCREEN_WIDTH-dateWidth);
    u8g2.drawStr(x+offset,y,sysTime);
    u8g2.setFont(NatRailSmall9);
    u8g2.drawStr(x,y+13,sysDate);
  }
  u8g2.sendBuffer();
}

void showUpdateIcon(bool show) {
  if (!showDataIcon) return;
  if (show) {
    if (noServiceClockIsActive) {
      u8g2.setFont(NatRailSmall9);
      u8g2.drawStr(0,-2,"\x81");
    } else {
      u8g2.setFont(NatRailTall12);
      u8g2.drawStr(0,50,"}");
      if (boardMode == MODE_LETBANE) setTubeFont();
      else u8g2.setFont(NatRailSmall9);
    }
    updateIconVisible = true;
  } else {
    if (noServiceClockIsActive) blankArea(0,0,6,6); else blankArea(0,50,6,13);
    if (boardMode == MODE_LETBANE && !noServiceClockIsActive) u8g2.drawHLine(0,LETBANE_RULE_Y,6);   // put back the part of the rule the icon covered
    updateIconVisible = false;
  }
  if (noServiceClockIsActive) u8g2.updateDisplayArea(0,0,1,1); else u8g2.updateDisplayArea(0,6,1,2);
}

/*
 * Setup / Notification Screen Layouts
*/
void showSetupScreen() {
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  centreMixedText("Departures Board - f\xF8rste ops\xE6tning",0,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  centreText("For at konfigurere Wi-Fi skal du forbinde til",18);
  centreMixedText("netv\xE6rket \"Departures Board\" og g\xE5 til",32,u8g2_font_6x10_tf);
  centreText("http://192.168.4.1 i en browser.",46);
  u8g2.sendBuffer();
}

void showNoDataScreen() {
  noServiceClockIsActive = false;
  u8g2.clearBuffer();
  char msg[60];
  u8g2.setFont(NatRailTall12);
  switch (boardMode) {
    case MODE_DKRAIL:
      sprintf(msg,"Ingen data tilg\xE6ngelig for stop-id \"%s\".",locationCode);
      break;
    case MODE_LETBANE:
      strcpy(msg,"Ingen data tilg\xE6ngelig for det valgte letbane-stop.");
      break;
    case MODE_DKBUS:
    case MODE_STOG:
    case MODE_METRO:
      sprintf(msg,"Ingen data tilg\xE6ngelig for stop-id \"%s\".",locationCode);
      break;
    case MODE_SE_METRO:
      sprintf(msg,"Inga data tillg\xE4ngliga f\xF6r h\xE5llplats-id \"%s\".",locationCode);
      break;
  }
  centreMixedText(msg,-1,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  if (isSwedishBoard()) {
    centreMixedText("Kontrollera att du valt en giltig plats",14,u8g2_font_6x10_tf);
    centreMixedText("G\xE5 till adressen nedan f\xF6r att v\xE4lja plats...",26,u8g2_font_6x10_tf);
  } else {
    centreText("Tjek at du har valgt en gyldig lokation",14);
    centreMixedText("G\xE5 til URL'en nedenfor for at v\xE6lge en lokation...",26,u8g2_font_6x10_tf);
  }
  centreText(myUrl,40);
  u8g2.sendBuffer();
}

void showSetupKeysHelpScreen() {
  u8g2.clearBuffer();
  char msg[60];
  u8g2.setFont(NatRailTall12);
  centreMixedText("Departures Board - Ops\xE6tning",-1,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  centreMixedText("Du skal nu indtaste dine API-n\xF8gler.",16,u8g2_font_6x10_tf);
  centreMixedText("G\xE5 til URL'en nedenfor for at starte...",28,u8g2_font_6x10_tf);
  u8g2.setFont(NatRailTall12);
  centreText(myUrl,50);
  u8g2.sendBuffer();
}

void showSetupCrsHelpScreen() {
  u8g2.clearBuffer();
  char msg[60];
  u8g2.setFont(NatRailTall12);
  centreMixedText("Departures Board - Ops\xE6tning",-1,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  centreMixedText("Du skal nu v\xE6lge en station.",16,u8g2_font_6x10_tf);
  centreMixedText("G\xE5 til URL'en nedenfor for at g\xF8re dette...",28,u8g2_font_6x10_tf);
  u8g2.setFont(NatRailTall12);
  centreText(myUrl,50);
  u8g2.sendBuffer();
}

// Shown when Rejseplanen answers 401/403. Used to be followed by an endless loop in every board mode -
// a bad key was assumed to mean nothing would ever work again - but a single rejected request is not
// necessarily a bad key (the API gave one board a rejection while the very same key was answering
// normally minutes later), and that loop froze the whole board until it was power-cycled. Now the
// screen is shown and the board keeps running: nextFetchDelay() retries every few minutes, and the
// first answer that succeeds redraws everything. firstLoad is set so that redraw starts from a clean
// screen rather than painting over this one.
void showTokenErrorScreen() {
  char msg[60];
  noServiceClockIsActive = false;
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  if (isSwedishBoard()) {
    centreMixedText("\xC5tkomst till Trafiklab nekad.",-1,u8g2_font_6x13_tf);
    u8g2.setFont(NatRailSmall9);
    centreMixedText("Du m\xE5ste ange en giltig API-nyckel,",14,u8g2_font_6x10_tf);
    centreMixedText("kontrollera att du skrivit den r\xE4tt nedan:",26,u8g2_font_6x10_tf);
  } else {
    centreMixedText("Adgang til Rejseplanen-databasen n\xE6gtet.",-1,u8g2_font_6x13_tf);
    u8g2.setFont(NatRailSmall9);
    centreMixedText("Du skal indtaste en gyldig API-n\xF8gle,",14,u8g2_font_6x10_tf);
    centreText("tjek at du har indtastet den korrekt nedenfor:",26);
  }
  sprintf(msg,"%s/keys.htm",myUrl);
  centreText(msg,40);
  u8g2.sendBuffer();
  firstLoad = true;
}

void showCRSErrorScreen() {
  noServiceClockIsActive = false;
  u8g2.clearBuffer();
  char msg[60];
  u8g2.setFont(NatRailTall12);
  sprintf(msg,"Rejseplanen stop-id'et \"%s\" er ikke gyldigt.",locationCode);
  centreText(msg,-1);
  u8g2.setFont(NatRailSmall9);
  centreText("Tjek at du har valgt en gyldig station.",14);
  centreMixedText("G\xE5 til URL'en nedenfor for at v\xE6lge en station...",26,u8g2_font_6x10_tf);
  centreText(myUrl,40);
  u8g2.sendBuffer();
}

void showFirmwareUpdateWarningScreen(const char *msg, int secs) {
  char countdown[60];
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  centreMixedText("Firmwareopdatering tilg\xE6ngelig",-1,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  centreText("En ny version af Departures Board-firmwaren",14);
  sprintf(countdown,"installeres om %d sekunder. Dette inkluderer:",secs);
  centreText(countdown,26);
  sprintf(countdown,"\"%s\"",msg);
  centreText(countdown,40);
  centreMixedText("* AFBRYD IKKE STR\xD8MMEN UNDER OPDATERINGEN *",54,u8g2_font_6x10_tf);
  u8g2.sendBuffer();
}

void showFirmwareUpdateProgress(int percent) {
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  centreText("Firmwareopdatering i gang",-1);
  u8g2.setFont(NatRailSmall9);
  progressBar("Opdaterer firmware",percent);
  centreMixedText("* AFBRYD IKKE STR\xD8MMEN UNDER OPDATERINGEN *",54,u8g2_font_6x10_tf);
  u8g2.sendBuffer();
}

void showUpdateCompleteScreen(const char *title, const char *msg1, const char *msg2, const char *msg3, int secs, bool showReboot) {
  char countdown[60];
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  centreMixedText(title,-1,u8g2_font_6x13_tf);
  u8g2.setFont(NatRailSmall9);
  centreMixedText(msg1,14,u8g2_font_6x10_tf);
  centreMixedText(msg2,26,u8g2_font_6x10_tf);
  centreMixedText(msg3,40,u8g2_font_6x10_tf);
  if (showReboot) sprintf(countdown,"Systemet genstarter om %d sekunder.",secs);
  else sprintf(countdown,"Systemet forts\xE6tter om %d sekunder.",secs);
  centreMixedText(countdown,54,u8g2_font_6x10_tf);
  u8g2.sendBuffer();
}

void showSwitchScreen() {
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);

  if (carouselActive) centreMixedText("Skifter til n\xE6ste karrusel-placering",20,u8g2_font_6x13_tf);
  else if (schedulerActive) centreMixedText("Skifter til n\xE6ste tidsplan-placering",20,u8g2_font_6x13_tf);
  else centreText("Skifter tilstand",20);
  u8g2.setFont(NatRailSmall9);
  centreMixedText("Venter p\xE5 baggrundsproces...",42,u8g2_font_6x10_tf);
  u8g2.sendBuffer();
}

/*
 * Utility functions
*/

// Saves a file (string) to the FFS
bool saveFile(String fName, String fData) {
  File f = LittleFS.open(fName,"w");
  if (f) {
    f.println(fData);
    f.close();
    return true;
  } else return false;
}

// Loads a file (string) from the FFS
String loadFile(String fName) {
  File f = LittleFS.open(fName,"r");
  if (f) {
    String result = f.readString();
    f.close();
    return result;
  } else return "";
}

// Get the Build Timestamp of the running firmware
String getBuildTime() {
  char timestamp[22];
  char buildtime[11];
  struct tm tm = {};

  sprintf(timestamp,"%s %s",__DATE__,__TIME__);
  strptime(timestamp,"%b %d %Y %H:%M:%S",&tm);
  sprintf(buildtime,"%02d%02d%02d%02d%02d",tm.tm_year-100,tm.tm_mon+1,tm.tm_mday,tm.tm_hour,tm.tm_min);
  return String(buildtime);
}

void checkPostWebUpgrade() {
  JsonDocument doc;
  char prevFirmware[15] = "0.0";
  char currentFirmware[8];

  if (LittleFS.exists("/fw.json")) {
    File file = LittleFS.open("/fw.json", "r");
    if (file) {
      DeserializationError error = deserializeJson(doc, file);
      if (!error) {
        JsonObject settings = doc.as<JsonObject>();

        if (settings["fw"].is<const char*>()) {
          strlcpy(prevFirmware,settings["fw"],sizeof(prevFirmware));
        }
      }
      file.close();
    }
  }

  if (prevFirmware[0]) {
    firmwareVersionString().toCharArray(currentFirmware,sizeof(currentFirmware));
    if (strcmp(prevFirmware,currentFirmware)) {
      // clean up old/dev files - still relevant for any board upgrading from a pre-2.0 release that
      // stored its web UI as loose files rather than embedded in the firmware image
      progressBar("Rydder op efter opgradering",45);
      LittleFS.remove("/index_d.htm");
      LittleFS.remove("/index.htm");
      LittleFS.remove("/keys.htm");
      LittleFS.remove("/nrelogo.webp");
      LittleFS.remove("/rdglogo.webp");
      LittleFS.remove("/tfllogo.webp");
      LittleFS.remove("/btlogo.webp");
      LittleFS.remove("/tube.webp");
      LittleFS.remove("/nr.webp");
      LittleFS.remove("/favicon.svg");
      LittleFS.remove("/favicon.png");
      LittleFS.remove("/webver");
    }
  }
}

int getTimeInMinutes();   // defined below

// Returns true if sleep mode is enabled and we're within the sleep period
bool isSnoozing() {
  if (forcedSleep || NSEclockIsActive) return true;
  if (forcedAwake) {
    if (button.secsSinceLastTap() >= stayAwakeSeconds) forcedAwake = false;
    else return false;
  }
  if (!sleepEnabled) return false;
  int myTime = getTimeInMinutes();
  if (sleepStarts > sleepEnds) {
    if ((myTime >= sleepStarts) || (myTime < sleepEnds)) return true; else return false;
  } else {
    if ((myTime >= sleepStarts) && (myTime < sleepEnds)) return true; else return false;
  }
}

// Stores/updates the url of our Web GUI
void updateMyUrl() {
  IPAddress ip = WiFi.localIP();
  snprintf(myUrl,sizeof(myUrl),"http://%u.%u.%u.%u",ip[0],ip[1],ip[2],ip[3]);
}

/*
 * Start-up configuration functions
 */

// Load the API keys from the file system (if they exist)
void loadApiKeys() {
  JsonDocument doc;

  if (LittleFS.exists("/apikeys.json")) {
    File file = LittleFS.open("/apikeys.json", "r");
    if (file) {
      DeserializationError error = deserializeJson(doc, file);
      if (!error) {
        JsonObject settings = doc.as<JsonObject>();

        if (settings["owmToken"].is<const char*>()) {
          strlcpy(openWeatherMapApiKey, settings["owmToken"], sizeof(openWeatherMapApiKey));
        }

        if (settings["rejseplanenKey"].is<const char*>()) {
          strlcpy(rejseplanenKey,settings["rejseplanenKey"],sizeof(rejseplanenKey));
        }
        if (settings["trafiklabKey"].is<const char*>()) {
          strlcpy(trafiklabKey,settings["trafiklabKey"],sizeof(trafiklabKey));
        }
        apiKeys = true;

      } else {
        // JSON deserialization failed - TODO
      }
      file.close();
    }
  }
}

void resetLocationIds() {
  strcpy(locationCode,"");
  dkRailIsSet = false;
  letbaneIsSet = false;
  dkBusIsSet = false;
  stogIsSet = false;
  metroIsSet = false;
  seMetroIsSet = false;
}

// A mode is in the rotation when it has a location AND the user has it ticked as active (the web config's
// "activeModes"; a board saved before that existed has every bit set, so every configured mode counts as before).
static bool modeEnabled(int mode) {
  bool isSet = (mode==MODE_DKRAIL && dkRailIsSet) || (mode==MODE_STOG && stogIsSet) || (mode==MODE_LETBANE && letbaneIsSet) ||
               (mode==MODE_DKBUS && dkBusIsSet) || (mode==MODE_METRO && metroIsSet) || (mode==MODE_SE_METRO && seMetroIsSet);
  return isSet && (activeModesMask & (1u << mode));
}

static bool otherModeEnabled() {
  for (int m=MODE_DKRAIL; m<=MODE_SE_METRO; m++) if (m != (int)boardMode && modeEnabled(m)) return true;
  return false;
}

void saveFirmwareInfo() {
  String fw = "{\"fw\":\"" + firmwareVersionString() + "\"}";
  saveFile("/fw.json",fw);
}

// Write a default config file so that the Web GUI works initially
void writeDefaultConfig() {
  String defaultConfig = "{\"lat\":0,\"lon\":0,\"weather\":true,\"sleep\":true,\"showDate\":true,\"update\":true,\"sleepStarts\":23,\"sleepEnds\":6,\"brightness\":20,\"mode\":3}"; // mode 3 = MODE_DKRAIL ("Tog")
  saveFile("/config.json",defaultConfig);
  resetLocationIds();
  saveFirmwareInfo();
}

bool pruneFromPhrase(char* input, const char* target) {
  // Find the first occurance of the target word or phrase
  char* pos = strstr(input,target);
  // If found, prune from here
  if (pos) {
      input[pos - input] = '\0';
      return true;
  }
  return false;
}

int getTimeInMinutes() {
  return (timeinfo.tm_hour * 60 + timeinfo.tm_min);
}

// True when the clock says it is night time. dayTime/nightTime are minutes after midnight and the night may run through
// midnight. Until the clock has been set the board stays on the day setting.
bool isItNightTime() {
  if (timeinfo.tm_year < 100) return false;
  int myTime = getTimeInMinutes();
  if (nightTime > dayTime) return (myTime >= nightTime) || (myTime < dayTime);
  return (myTime >= nightTime) && (myTime < dayTime);
}

// Put the panel on the brightness that belongs to the time of day
void configDayNight() {
  u8g2.setContrast(isNightTime ? brightnessNight : brightness);
}

void loadSlot(JsonObjectConst slot, bool isDefault, boardModes requestedMode) {
  if (requestedMode == MODE_NEXTMODE) {
    // Circular order: DKRAIL (Tog) -> STOG (S-tog) -> LETBANE (Letbane) -> DKBUS (Bus) -> METRO -> SE_METRO
    // (Stockholm tunnelbana) -> (back to Tog). Only configured modes are visited; with none other configured it stays put.
    static const boardModes order[] = { MODE_DKRAIL, MODE_STOG, MODE_LETBANE, MODE_DKBUS, MODE_METRO, MODE_SE_METRO };
    const int n = sizeof(order)/sizeof(order[0]);
    int cur = 0;
    for (int i=0;i<n;i++) if (order[i]==boardMode) cur = i;
    for (int step=1; step<n; step++) {
      boardModes cand = order[(cur+step)%n];
      if (modeEnabled(cand)) { boardMode = cand; break; }
    }
  } else if (!(isDefault && resumeLiveMode)) {
    if (slot["mode"].is<int>()) boardMode = slot["mode"];
  }

  switch (boardMode) {
    case MODE_DKRAIL:
      if (slot["dkCrs"].is<const char*>())            strlcpy(locationCode, slot["dkCrs"], sizeof(locationCode));
      if (slot["dkCallingStopId"].is<const char*>())  strlcpy(dkCallingStopId, slot["dkCallingStopId"], sizeof(dkCallingStopId));
      if (slot["dkCallingStation"].is<const char*>()) strlcpy(callingStation, slot["dkCallingStation"], sizeof(callingStation));
      dkProducts = slot["dkProducts"].is<int>() ? slot["dkProducts"].as<int>() : 31;
      if (isDefault) {
        if (slot["dkName"].is<const char*>())         strlcpy(locationName, slot["dkName"], sizeof(locationName));
        if (slot["dkLat"].is<float>())                locationLat = slot["dkLat"];
        if (slot["dkLon"].is<float>())                locationLon = slot["dkLon"];
      } else {
        if (slot["name"].is<const char*>())           strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())                  locationLat = slot["lat"];
        if (slot["lon"].is<float>())                  locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      convertDanishToLatin1(callingStation, sizeof(callingStation));
      break;

    case MODE_LETBANE:
      if (slot["letbaneId"].is<const char*>())  strlcpy(locationCode, slot["letbaneId"], sizeof(locationCode));
      if (isDefault) {
        if (slot["letbaneName"].is<const char*>()) strlcpy(locationName, slot["letbaneName"], sizeof(locationName));
        if (slot["letbaneLat"].is<float>())         locationLat = slot["letbaneLat"];
        if (slot["letbaneLon"].is<float>())         locationLon = slot["letbaneLon"];
      } else {
        if (slot["name"].is<const char*>()) strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())          locationLat = slot["lat"];
        if (slot["lon"].is<float>())          locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      break;

    case MODE_DKBUS:
      if (slot["dkBusId"].is<const char*>())  strlcpy(locationCode, slot["dkBusId"], sizeof(locationCode));
      if (isDefault) {
        if (slot["dkBusName"].is<const char*>()) strlcpy(locationName, slot["dkBusName"], sizeof(locationName));
        if (slot["dkBusLat"].is<float>())         locationLat = slot["dkBusLat"];
        if (slot["dkBusLon"].is<float>())         locationLon = slot["dkBusLon"];
      } else {
        if (slot["name"].is<const char*>()) strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())          locationLat = slot["lat"];
        if (slot["lon"].is<float>())          locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      break;

    case MODE_STOG:
      // Dedicated S-tog board - reuses the DK Rail rail-style rendering pipeline entirely (see
      // useSTogStyle()), just with its own location slot (so it can be configured independently of,
      // and alongside, a MODE_DKRAIL location - e.g. DK Tog at Odense plus S-tog at København H)
      // and a fetch that's always S-tog-only (see fetchDeparturesTask()'s MODE_STOG case).
      if (slot["stogId"].is<const char*>())  strlcpy(locationCode, slot["stogId"], sizeof(locationCode));
      if (isDefault) {
        if (slot["stogName"].is<const char*>()) strlcpy(locationName, slot["stogName"], sizeof(locationName));
        if (slot["stogLat"].is<float>())         locationLat = slot["stogLat"];
        if (slot["stogLon"].is<float>())         locationLon = slot["stogLon"];
      } else {
        if (slot["name"].is<const char*>()) strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())          locationLat = slot["lat"];
        if (slot["lon"].is<float>())          locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      break;

    case MODE_METRO:
      // Dedicated Copenhagen Metro board - reuses the DK Rail rail-style rendering pipeline entirely
      // (see useMetroStyle()), just with its own location slot (so it can be configured independently
      // of, and alongside, a MODE_DKRAIL/MODE_STOG location) and a fetch that's always Metro-only (see
      // fetchDeparturesTask()'s MODE_METRO case).
      if (slot["metroId"].is<const char*>())  strlcpy(locationCode, slot["metroId"], sizeof(locationCode));
      if (isDefault) {
        if (slot["metroName"].is<const char*>()) strlcpy(locationName, slot["metroName"], sizeof(locationName));
        if (slot["metroLat"].is<float>())         locationLat = slot["metroLat"];
        if (slot["metroLon"].is<float>())         locationLon = slot["metroLon"];
      } else {
        if (slot["name"].is<const char*>()) strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())          locationLat = slot["lat"];
        if (slot["lon"].is<float>())          locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      break;

    case MODE_SE_METRO:
      // Stockholm tunnelbana (Trafiklab) - its own location slot, so it can sit alongside any Danish mode.
      tl();   // create the client now, on this core, before the fetch task first wants it
      if (slot["seMetroId"].is<const char*>())  strlcpy(locationCode, slot["seMetroId"], sizeof(locationCode));
      if (isDefault) {
        if (slot["seMetroName"].is<const char*>()) strlcpy(locationName, slot["seMetroName"], sizeof(locationName));
        if (slot["seMetroLat"].is<float>())         locationLat = slot["seMetroLat"];
        if (slot["seMetroLon"].is<float>())         locationLon = slot["seMetroLon"];
      } else {
        if (slot["name"].is<const char*>()) strlcpy(locationName, slot["name"], sizeof(locationName));
        if (slot["lat"].is<float>())          locationLat = slot["lat"];
        if (slot["lon"].is<float>())          locationLon = slot["lon"];
      }
      convertDanishToLatin1(locationName, sizeof(locationName));
      break;

  }
}

// Load the configuration settings (if they exist, if not create a default set for the Web GUI page to read)
// applyStartupMode: true only for the two loadConfig() calls setup() itself makes during an actual
// power-on/restart boot sequence (early-params pass and the later full pass once the clock's set) -
// every other call site (the physical mode button, a web config Save, a scheduler/carousel switch)
// leaves this at its default false, so none of those live-operation paths are affected by it. See
// "startupMode"'s own comment below for why this needs to be a separate flag from coldBoot.
void loadConfig(bool coldBoot = false, boardModes requestedMode = MODE_LOADCONFIG, bool applyStartupMode = false) {
  JsonDocument doc;

  // Set defaults
  strcpy(hostname,defaultHostname);

  timezone = String(defaultTimezone);
  resetLocationIds();

  schedulerActive = false;
  carouselActive = false;
  resumeLiveMode = false;

  if (LittleFS.exists("/config.json")) {
    File file = LittleFS.open("/config.json", "r");
    if (file) {
      DeserializationError error = deserializeJson(doc, file);
      if (!error) {
        JsonObject settings = doc.as<JsonObject>();

        // Load common settings
        if (settings["dkCrs"].is<const char*>() && strlen(settings["dkCrs"])) dkRailIsSet = true; else dkRailIsSet = false;
        if (settings["letbaneId"].is<const char*>() && strlen(settings["letbaneId"])) letbaneIsSet = true; else letbaneIsSet = false;
        if (settings["dkBusId"].is<const char*>() && strlen(settings["dkBusId"])) dkBusIsSet = true; else dkBusIsSet = false;
        if (settings["stogId"].is<const char*>() && strlen(settings["stogId"])) stogIsSet = true; else stogIsSet = false;
        if (settings["metroId"].is<const char*>() && strlen(settings["metroId"])) metroIsSet = true; else metroIsSet = false;
        if (settings["seMetroId"].is<const char*>() && strlen(settings["seMetroId"])) seMetroIsSet = true; else seMetroIsSet = false;
        // Which modes are ticked active in the web config. Absent (an older config) or empty = no restriction.
        activeModesMask = 0xFFFF;
        JsonArray activeModes = settings["activeModes"].as<JsonArray>();
        if (!activeModes.isNull() && activeModes.size() > 0) {
          uint16_t mask = 0;
          for (JsonVariant v : activeModes) {
            int m = v.as<int>();
            if (m >= 0 && m < 16) mask |= (uint16_t)(1u << m);
          }
          if (mask) activeModesMask = mask;
        }

        if (settings["hostname"].is<const char*>())   strlcpy(hostname, settings["hostname"], sizeof(hostname));
        if (settings["showDate"].is<bool>())          dateEnabled = settings["showDate"];
        if (settings["showFullCalling"].is<bool>())   showFullCalling = settings["showFullCalling"];
        if (settings["showFullMsgs"].is<bool>())      showFullMsgs = settings["showFullMsgs"];
        if (settings["showClockNoServices"].is<bool>()) showClockNoServices = settings["showClockNoServices"];
        if (settings["sleep"].is<bool>())             sleepEnabled = settings["sleep"];
        if (settings["darkSleep"].is<bool>())         sleepClock = !settings["darkSleep"];
        if (settings["fastRefresh"].is<bool>())       apiRefreshRate = settings["fastRefresh"] ? FASTDATAUPDATEINTERVAL : DATAUPDATEINTERVAL;
        if (settings["apiBudgetPacing"].is<bool>())    apiBudgetPacingEnabled = settings["apiBudgetPacing"];
        // Clamped rather than just narrowed - apiMonthlyBudget is a uint16_t (see its own comment on
        // why), so an entry above 65535 would otherwise silently wrap to a small, wrong-looking number
        // instead of the large-but-out-of-range one the user actually typed.
        if (settings["apiMonthlyBudget"].is<int>())    apiMonthlyBudget = constrain(settings["apiMonthlyBudget"].as<int>(),0,65535);
        if (settings["weather"].is<bool>())           weatherEnabled = settings["weather"];
        if (settings["update"].is<bool>())            firmwareUpdates = settings["update"];
        if (settings["updateDaily"].is<bool>())       dailyUpdateCheck = settings["updateDaily"];
        {   // "HH:MM" - or a whole hour as a number, as saved by earlier versions
          int sh, sm;
          if (settings["sleepStarts"].is<const char*>() && sscanf(settings["sleepStarts"], "%d:%d", &sh, &sm) == 2) sleepStarts = (sh * 60) + sm;
          else if (settings["sleepStarts"].is<int>()) sleepStarts = settings["sleepStarts"].as<int>() * 60;
          if (settings["sleepEnds"].is<const char*>() && sscanf(settings["sleepEnds"], "%d:%d", &sh, &sm) == 2) sleepEnds = (sh * 60) + sm;
          else if (settings["sleepEnds"].is<int>()) sleepEnds = settings["sleepEnds"].as<int>() * 60;
        }
        if (settings["brightness"].is<int>())         brightness = settings["brightness"];
        brightnessNight = settings["brightnessNight"].is<int>() ? settings["brightnessNight"].as<int>() : brightness;   // no night level saved: same as day
        {
          int dh, dm;
          dayTime = 480; nightTime = 1320;
          if (settings["dayTime"].is<const char*>() && sscanf(settings["dayTime"], "%d:%d", &dh, &dm) == 2) dayTime = (dh * 60) + dm;
          if (settings["nightTime"].is<const char*>() && sscanf(settings["nightTime"], "%d:%d", &dh, &dm) == 2) nightTime = (dh * 60) + dm;
        }
        maxTogServices = settings["maxTogServices"].is<int>() ? constrain(settings["maxTogServices"].as<int>(), 3, DKRAIL_LETBANE_MAX_SERVICES) : DKRAIL_LETBANE_MAX_SERVICES;
        // earlier versions only had "long press shows the clock" (longPressClock)
        longPressAction = settings["longPressAction"].is<int>() ? settings["longPressAction"].as<int>() : (settings["longPressClock"].as<bool>() ? 1 : 0);
        doublePressAction = settings["doublePressAction"].is<int>() ? settings["doublePressAction"].as<int>() : 0;
        button.setDoubleTapWindow(doublePressAction ? 400 : 0);   // no double tap action: a short tap acts at once
        if (settings["sleepUseBigClock"].is<bool>())  useNSEclockForSleep = (settings["sleepUseBigClock"] && sleepClock);

        if (settings["noScroll"].is<bool>())          noScrolling = settings["noScroll"];
        if (settings["flip"].is<bool>())              flipScreen = settings["flip"];
        if (settings["touch"].is<bool>())             touchEnabled = settings["touch"];
        if (settings["dataIcon"].is<bool>())          showDataIcon = settings["dataIcon"];
        if (settings["forceWakeTime"].is<int>())      stayAwakeSeconds = settings["forceWakeTime"];
        if (settings["TZ"].is<const char*>())         timezone = settings["TZ"].as<String>();
        if (settings["nrTimeOffset"].is<int>())       nrTimeOffset = settings["nrTimeOffset"];
        if (settings["hidePlatform"].is<bool>())      hidePlatform = settings["hidePlatform"];
        if (settings["hideOrdinals"].is<bool>())      hideOrdinals = settings["hideOrdinals"];
        if (settings["showTubeLocation"].is<bool>())  showTubeCurrentLocation = settings["showTubeLocation"];
        if (settings["showServiceMsgs"].is<bool>())   showServiceMsgs = settings["showServiceMsgs"];

        if (settings["enableScheduler"].is<bool>())   enableScheduler = settings["enableScheduler"];
        if (settings["enableCarousel"].is<bool>())    enableCarousel = settings["enableCarousel"];

        if (settings["rssUrl"].is<const char*>())     rssURL = settings["rssUrl"].as<String>();
        if (settings["rssName"].is<const char*>())    rssName = settings["rssName"].as<String>();
        if (rssURL != "") rssEnabled = true; else rssEnabled = false;
        if (settings["rssPriority"].is<bool>())       rssPriority = settings["rssPriority"];

        if (requestedMode != MODE_NEXTMODE) {
          // "startupMode" is a separate, explicitly-chosen setting from "mode" (see web/index.htm's
          // own comment on its dedicated dropdown) - "mode" also doubles as "whatever mode is
          // currently live", updated every time the web config's tab+Save is used to switch modes on
          // the running board, which is why a plain reboot used to always come back up in whatever
          // mode happened to be selected the last time anyone hit Save, even if that was only meant
          // as a quick look rather than a new daily default. Only consulted here when
          // applyStartupMode is set (i.e. only during setup()'s own boot-sequence calls to this
          // function) - falls back to "mode" when absent, so an existing config saved before this
          // field existed behaves exactly as it did before.
          if (applyStartupMode && settings[F("startupMode")].is<int>()) {
            boardMode = settings[F("startupMode")];
          } else if (settings[F("mode")].is<int>()) {
            boardMode = settings[F("mode")];
          }
        }

        // Resume the live mode after a wake from sleep (see wakeMode). Only for a plain board: the scheduler and
        // the carousel pick the mode by time/slot, and the mode must still be configured and ticked active.
        if (wakeMode != MODE_LOADCONFIG) {
          if (!coldBoot && requestedMode == MODE_LOADCONFIG && !applyStartupMode && !enableScheduler && !enableCarousel && modeEnabled(wakeMode)) {
            boardMode = wakeMode;
            resumeLiveMode = true;
          }
          wakeMode = MODE_LOADCONFIG;
        }

        if (coldBoot) {
          // Just load base parameters at boot, clock not set yet so exit
          file.close();
          return;
        }

        // Work out what board mode we're in
        JsonArray scheduler = settings["scheduler"].as<JsonArray>();
        JsonArray carousel = settings["carousel"].as<JsonArray>();

        if (enableScheduler && !scheduler.isNull() && scheduler.size() > 0 && (requestedMode==MODE_LOADCONFIG || requestedMode==MODE_NEXTSCHEDULE)) {
          if (requestedMode == MODE_LOADCONFIG) {
            int currentMins = getTimeInMinutes();
            int activeIndex = -1;

            // Iterate through the sorted schedule to find the last entry that has already started
            for (int i = 0; i < scheduler.size(); i++) {
              const char* timeStr = scheduler[i]["time"];
              if (timeStr) {
                int h, m;
                if (sscanf(timeStr, "%d:%d", &h, &m) == 2) {
                  int entryMins = h * 60 + m;
                  if (entryMins <= currentMins) {
                    activeIndex = i;
                  } else {
                    // Since the array is chronologically sorted, the first entry strictly
                    // greater than the current time implies we've passed the active one.
                    break;
                  }
                }
              }
            }

            // If activeIndex is still -1, it means the current time is before the first entry
            // of the day. Because of midnight wrap-around, the active entry is the LAST entry
            // from the previous day.
            if (activeIndex == -1) {
              activeIndex = scheduler.size() - 1;
            }

            // Save the active entry index (for touch)
            currentScheduleSlot = activeIndex;
            numScheduleSlots = scheduler.size();

            // The next entry simply follows the active one, wrapping back to 0 at the end of the array
            int nextIndex = (activeIndex + 1) % scheduler.size();

            JsonObject currentSchedule = scheduler[activeIndex];
            loadSlot(currentSchedule,false,requestedMode);
            schedulerActive = true;

            // Save the time of the active entry
            const char* timeStrActive = scheduler[activeIndex]["time"];
            if (timeStrActive) {
              int h, m;
              if (sscanf(timeStrActive, "%d:%d", &h, &m) == 2) {
                activeSlotEventTime = h * 60 + m; // The time (in minutes) of the active event
              }
            }

            // Save the time of the next entry (for the loop scheduler)
            const char* timeStr = scheduler[nextIndex]["time"];
            if (timeStr) {
              int h, m;
              if (sscanf(timeStr, "%d:%d", &h, &m) == 2) {
                nextSlotEventTime = h * 60 + m; // The time (in minutes) of the next change
              }
            }
          } else {
            // Push on to the next schedule slot via touch
            currentScheduleSlot = (currentScheduleSlot + 1) % numScheduleSlots;
            JsonObject currentSchedule = scheduler[currentScheduleSlot];
            loadSlot(currentSchedule,false,requestedMode);
            schedulerActive = true;
          }
        } else if (enableCarousel && !carousel.isNull() && carousel.size() > 0 && requestedMode == MODE_LOADCONFIG) {
          numCarouselSlots = carousel.size();
          if (currentCarouselSlot >= numCarouselSlots) currentCarouselSlot = 0;
          JsonObject currentCarousel = carousel[currentCarouselSlot];
          loadSlot(currentCarousel,false,requestedMode);
          carouselActive = true;

          // Work out when the next change occurs
          activeSlotEventTime = getTimeInMinutes();
          if (currentCarousel["duration"].is<int>()) nextSlotEventTime = currentCarousel["duration"];
          nextSlotEventTime = (activeSlotEventTime + nextSlotEventTime) % 1440;

        } else {
          // Plain board mode as defined by the user
          loadSlot(settings,true,requestedMode);
        }
      } else {
        // JSON deserialization failed - TODO
      }
      file.close();
    }
  } else if (apiKeys) writeDefaultConfig();
}

void buildRssMessage() {
  if (rss.numRssTitles>0) {
    char feedName[40];
    strlcpy(feedName,rssName.c_str(),sizeof(feedName));
    convertFeedTextToBoardText(feedName);   // the name comes from the web page as UTF-8 ("B\xc3\xb8rsen")
    snprintf(rssMessage,MAXMESSAGESIZE,"%s: %s",feedName,rss.rssTitle[0]);
    for (int i=1;i<rss.numRssTitles;i++) {
      if (strlen(rssMessage) + strlen(rss.rssTitle[i]) + 1 < MAXMESSAGESIZE) {
        strcat(rssMessage,"\x90");
        strcat(rssMessage,rss.rssTitle[i]);
      } else {
        break;
      }
    }
  } else {
    rssMessage[0] = '\0';
  }
}

void updateRssFeed() {
  if (lastRssUpdateResult=rss.loadFeed(rssURL); lastRssUpdateResult == UPD_SUCCESS) {
    nextRssUpdate = millis() + RSSUPDATEINTERVAL; // update every ten minutes
    buildRssMessage();
  }
  else nextRssUpdate = millis() + (RSSUPDATEINTERVAL/2); // Failed so try again in 5 minutes
}

// Update the current weather message if weather updates are enabled and we have a lat/lon for the selected location
void updateCurrentWeather(float latitude, float longitude) {
  nextWeatherUpdate = millis() + WEATHERUPDATEINTERVAL;
  if (!latitude || !longitude) return; // No location co-ordinates
  weatherMsg[0]='\0';
  lastWeatherUpdateResult = currentWeather.updateWeather(openWeatherMapApiKey, latitude, longitude);
  if (lastWeatherUpdateResult == UPD_SUCCESS) strlcpy(weatherMsg,currentWeather.currentWeatherMessage,MAXWEATHERSIZE);
}

void checkWeatherUpdate(float prevLat, float prevLon) {
  if (weatherEnabled && (prevLat!=locationLat || prevLon!=locationLon)) {
    prevProgressBarPosition = 114;
    progressBar("Henter vejrdata",60);
    updateCurrentWeather(locationLat,locationLon);
  }
}

// Soft reset/reload the board.
void softResetBoard(boardModes requestedMode) {
  boardModes previousMode = boardMode;
  String prevRssUrl = rssURL;
  float prevLat = locationLat;
  float prevLon = locationLon;
  bool prevWeatherEnabled = weatherEnabled;

  // Reload the settings
  loadConfig(false,requestedMode);
  if (flipScreen) u8g2.setFlipMode(1); else u8g2.setFlipMode(0);
  if (timezone!="") {
    setenv("TZ",timezone.c_str(),1);
  } else {
    setenv("TZ",defaultTimezone,1);
  }
  tzset();
  u8g2.clearBuffer();
  drawStartupHeading();
  if (requestedMode==MODE_NEXTMODE) centreText("Skifter tilstand...",53);
  u8g2.updateDisplay();

  // Force an update asap
  nextDataUpdate = 0;
  nextWeatherUpdate = millis()+60000; // Ensure the weather is updated after the data feed
  nextRssUpdate += 30000;
  isScrollingService = false;
  isScrollingStops = false;
  isScrollingPrimary = false;
  noServiceClockIsActive = false;
  isSleeping = false;
  forcedSleep = false;
  firstLoad = true;
  noDataLoaded = true;
  noDataFailureStreak = 0;
  viaTimer = 0;
  timer = 0;
  serviceTimer = 0;
  prevProgressBarPosition = 133;
  startupProgressPercent = 70;
  currentMessage = 0;
  prevMessage = 0;
  prevScrollStopsLength = 0;
  isShowingVia = false;
  line3Service = 0;
  prevService = 0;
  fetchComplete = false;
  nextSchedulerCheck = millis()+10000;
  if (!weatherEnabled) weatherMsg[0] = '\0';
  else if (!prevWeatherEnabled) {
    // force a weather update, even if the location hasn't changed
    prevLat = 0;
    prevLon = 0;
  }

  if (rssEnabled && prevRssUrl != rssURL) {
    rssMessage[0] = '\0';
    if (boardMode == MODE_DKRAIL || boardMode == MODE_LETBANE || boardMode == MODE_STOG || boardMode == MODE_METRO || boardMode == MODE_SE_METRO) {
      prevProgressBarPosition = 95;
      progressBar("Opdaterer RSS-nyheder",50);
      updateRssFeed();
    }
  } else if (rssEnabled && previousMode != boardMode && boardMode != MODE_DKBUS) {
    buildRssMessage();
  }

  switch (boardMode) {
    case MODE_DKRAIL:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initialiserer Tog",70);
      break;

    case MODE_LETBANE:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initialiserer Letbane",70);
      break;

    case MODE_DKBUS:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initialiserer Rejseplanen Bus",70);
      break;

    case MODE_STOG:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initialiserer S-tog",70);
      break;

    case MODE_METRO:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initialiserer Metro",70);
      break;

    case MODE_SE_METRO:
      checkWeatherUpdate(prevLat,prevLon);
      progressBar("Initierar Tunnelbana",70);
      break;
  }
  station.numServices=0;
  messages.numMessages=0;
}

// Handle switching to next board mode or carousel/scheduler slot (touch sensor)
void switchToNextMode() {
  if ((carouselActive && numCarouselSlots<2) || (schedulerActive && numScheduleSlots<2)) return;  // Nothing to switch to

  if (fetchInProgress) {
    // Wait for the background fetch to finish before we soft reset
    showSwitchScreen();
    while (fetchInProgress) delay(50);
  }

  if (carouselActive) {
    currentCarouselSlot = (currentCarouselSlot + 1) % numCarouselSlots;
    softResetBoard(MODE_LOADCONFIG);
  }
  else if (schedulerActive) softResetBoard(MODE_NEXTSCHEDULE);
  else if (otherModeEnabled()) softResetBoard(MODE_NEXTMODE); // Check there's at least two configured modes
}

// WiFiManager callback, entered config mode
void wmConfigModeCallback (WiFiManager *myWiFiManager) {
  showSetupScreen();
  wifiConfigured = true;
}

/*
 * Firmware / Web GUI Update functions
*/
bool isFirmwareUpdateAvailable() {
  int dotPos = ghUpdate.releaseId.indexOf(".");
  int releaseMajor = ghUpdate.releaseId.substring(0,dotPos).toInt();
  int releaseMinor = ghUpdate.releaseId.substring(dotPos+1).toInt();
  if (VERSION_MAJOR > releaseMajor) return false;
  if ((VERSION_MAJOR == releaseMajor) && (VERSION_MINOR >= releaseMinor)) return false;
  return true;
}

// Callback function for displaying firmware update progress
void update_progress(int cur, int total) {
  int percent = ((cur * 100)/total);
  showFirmwareUpdateProgress(percent);
}

// Attempts to install newer firmware if available
bool checkForFirmwareUpdate() {
  bool result = true;

  if (!isFirmwareUpdateAvailable()) return result;

  // Check that we found the firmware.bin file in the release assets
  if (ghUpdate.firmwareURL.length()==0) return result;

  for (int i=30;i>=0;i--) {
    showFirmwareUpdateWarningScreen(ghUpdate.releaseDescription.c_str(),i);
    delay(1000);
  }
  u8g2.clearDisplay();
  prevProgressBarPosition=0;
  showFirmwareUpdateProgress(0);  // So we don't have a blank screen
  WiFiClientSecure client;
  client.setInsecure();
  httpUpdate.onProgress(update_progress);
  httpUpdate.rebootOnUpdate(false); // Don't auto reboot, we'll handle it

  HTTPUpdateResult ret = httpUpdate.handleUpdate(client, ghUpdate.firmwareURL);
  const char* msgTitle = "Firmwareopdatering";
  switch (ret) {
    case HTTP_UPDATE_FAILED:
      char msg[60];
      sprintf(msg,"Opdateringen mislykkedes med fejl %d.",httpUpdate.getLastError());
      result=false;
      for (int i=20;i>=0;i--) {
        showUpdateCompleteScreen(msgTitle,msg,httpUpdate.getLastErrorString().c_str(),"",i,false);
        delay(1000);
      }
      break;

    case HTTP_UPDATE_NO_UPDATES:
      for (int i=10;i>=0;i--) {
        showUpdateCompleteScreen(msgTitle,"","Ingen firmwareopdateringer var tilg\xE6ngelige.","",i,false);
        delay(1000);
      }
      break;

    case HTTP_UPDATE_OK:
      for (int i=20;i>=0;i--) {
        showUpdateCompleteScreen(msgTitle,"Firmwareopdateringen blev gennemf\xF8rt.","For mere information, bes\xF8g URL'en nedenfor:","github.com/miketerkelsen/departure-board-danish/releases",i,true);
        delay(1000);
      }
      ESP.restart();
      break;
  }
  u8g2.clearDisplay();
  drawStartupHeading();
  u8g2.sendBuffer();
  return result;
}

/*
 * Station Board functions - pulling updates and animating the Departures Board main display
 */

// Draws a small stylised train at (x,y), side-on - two body cars with plain empty space between
// them, then a front car whose nose tapers from the roofline down to a point level with the
// bottom, like a real locomotive viewed from the side. Used by the "departed" animation (see the
// trigger block in departureBoardLoop()). Pure line-drawing primitives rather than a font glyph,
// since there's no source to add a new character to the hand-built fonts from.
// Clears whichever of a w x h box's 4 corner pixels are requested, giving a light 1px-rounded look
// on just those corners - u8g2's own drawRBox() only rounds all 4 uniformly, with no way to pick
// individual ones.
// Clears an L-shaped r x r notch (keeping the innermost diagonal pixel(s), so it reads as a curve
// rather than a straight diagonal chop) at whichever corners of a w x h box are requested - u8g2's
// own drawRBox() only rounds all 4 corners uniformly, with no way to pick individual ones.
// Starting over with something plain and simple, built entirely from u8g2's own tested primitives
// (drawRBox/drawTriangle) rather than hand-rolled corner-pixel math - that approach went through
// several rounds without landing on something that actually looked right, and kept introducing new
// bugs of its own. Three identical rounded cars, uniformly rounded on all four corners (no
// per-corner logic to get wrong), then a plain triangular nose. Tune carW/carH/gap/noseLen/r here.
void drawTrainIcon(int x, int y) {
  const int carW=9, carH=8, gap=1;
  int cx = x;
  // Three plain sharp-cornered rectangles, 1px gap between each - the joints between cars stay sharp.
  for (int i=0;i<3;i++) {
    u8g2.drawBox(cx,y,carW,carH);
    cx += carW+gap;
  }
  // Round the rear corners of car 1 (top-left, bottom-left) by nicking a single pixel off each.
  u8g2.setDrawColor(0);
  u8g2.drawPixel(x,y);
  u8g2.drawPixel(x,y+carH-1);
  u8g2.setDrawColor(1);
  cx -= gap; // the nose sits flush against the front rectangle, no gap before it
  // Nose: bottom-anchored taper, one column at a time (drawTriangle() left the bottom row 1px short
  // of the rectangles' own bottom edge on real hardware, so the point never sat flush). The front-top
  // corner is softened by starting the taper at 7px instead of a flush 8px, and the front-bottom is
  // blunted by ending at a 2px-tall edge instead of a single sharp pixel.
  const int noseHeights[] = {7,6,4,2};
  for (int i=0;i<4;i++) {
    int h = noseHeights[i];
    u8g2.drawVLine(cx+i,y+carH-h,h);
  }
}

// Shifts station.service[] down by one slot, as if the just-departed train had already dropped off
// the list - used once the "departed" animation finishes (departureBoardLoop()), since the next
// real data fetch may not have landed by then and simply redrawing service[0] again would show the
// very departure that just animated away, looking like nothing happened. A plain struct copy is
// safe here (rdService has no pointers/dynamic members); this is only ever a temporary bridge until
// the next real fetch overwrites station wholesale and re-establishes ground truth.
// Tog mode (stopsInBoard) gets every departure's stop list inside the board response itself, and the fetch
// worker's result buffer (xfrStation) keeps all of them until the NEXT fetch that gets a response overwrites it - while
// station only ever holds the stops of the primary and next departure. So whenever a train becomes
// primary or next without having its stops (the one before it left, or several left together, or a
// repeat was dropped), look them up there by identity - same journey id and scheduled time, not by
// position, so no bookkeeping to drift - instead of leaving the board without stops until a refetch
// that, once the monthly budget slows the refresh interval, can be minutes away. Not while a fetch is
// running (the buffer is being rewritten) or has finished but isn't applied yet (it then describes a newer
// list than station does). A train that splits (" og " in its destination) is left alone: the split point
// only comes from the per-train lookup the next fetch does.
static bool stopsFromBoardBuffer(int idx, char *calling, size_t callingSize) {
  if (idx >= station.numServices) return false;
  const rdService &svc = station.service[idx];
  if (!svc.serviceID[0] || strstr(svc.destination," og ")) return false;
  for (int k=0; k<xfrStation.numServices; k++) {
    const rdiService &x = xfrStation.service[k];
    if (x.calling[0] && strcmp(x.serviceID,svc.serviceID)==0 && strcmp(x.sTime,svc.sTime)==0) {
      strlcpy(calling, x.calling, callingSize);
      return true;
    }
  }
  return false;
}

void restoreStopsFromBoardBuffer() {
  if (boardMode != MODE_DKRAIL || fetchInProgress || fetchComplete) return;
  if (!station.callingKnown && stopsFromBoardBuffer(0, station.calling, sizeof(station.calling))) station.callingKnown = true;
  if (!station.nextCallingKnown && stopsFromBoardBuffer(1, station.nextCalling, sizeof(station.nextCalling))) station.nextCallingKnown = true;
}

// Line + direction -> stops lookup for the primary departure after a promotion: a pure local cache read, no fetch.
// S-tog and the Copenhagen Metro use the Rejseplanen client's cache; the Stockholm tunnelbana has its own.
static bool lookupLineDirCalling() {
  if (boardMode == MODE_SE_METRO) {
    station.origin[0] = '\0';
    trafiklabClient *c = tl();
    return c && c->lookupCachedCalling(station.service[0].via, station.service[0].destination, station.calling, sizeof(station.calling));
  }
  return (boardMode == MODE_STOG || boardMode == MODE_METRO) &&
         rejseplanenData.lookupCachedCalling(station.service[0].via, station.service[0].destination, station.calling, sizeof(station.calling), station.origin, sizeof(station.origin));
}

void promoteNextService() {
  if (station.numServices > 1) {
    for (int i=0;i<station.numServices-1;i++) station.service[i] = station.service[i+1];
    station.numServices--;
  } else if (station.numServices == 1) {
    station.numServices = 0;
  }
}

// S-tog services get a distinct look: a line-letter badge (e.g. a solid square with a "A" punched
// out of it) in place of the scheduled time, and a Letbane-style minute countdown in place of
// "Forventet HH:MM"/"Rettidig". Two ways in:
//  - MODE_STOG is a dedicated S-tog board (its own location slot, always fetched S-tog-only - see
//    fetchDeparturesTask()) - every row uses the style, at whichever station it's configured for.
//  - MODE_DKRAIL is gated per-service (not just per-board), and only at København H, so a mixed
//    board there (e.g. IC and S-tog both selected) still shows IC/Re/etc. services normally - only
//    rows that are actually S-tog (svc.isSTog, from Rejseplanen's catOut field) switch style. Since
//    S-tog only ever appears in a MODE_DKRAIL board when the S-tog product checkbox is selected in
//    the first place, checking isSTog naturally covers "only with the S-tog checkbox checked" too.
bool useSTogStyle(int idx) {
  if (idx>=station.numServices) return false;
  if (boardMode==MODE_STOG) return true;
  return boardMode==MODE_DKRAIL && station.service[idx].isSTog && strcmp(locationCode,RJ_KBH_H_STOP_ID)==0;
}

// Copenhagen Metro's own dedicated board - same badge-style/countdown treatment as useSTogStyle(),
// just always MODE_METRO (its own dedicated location slot, always fetched Metro-only - see
// fetchDeparturesTask() - so unlike S-tog there's no mixed-board/per-service case to check).
bool useMetroStyle(int idx) {
  if (idx>=station.numServices) return false;
  return isMetroBoard();
}

// Rejseplanen has no seconds-resolution "time to arrival" field (unlike TfL), so approximate a
// countdown from the service's (possibly realtime) HH:MM against the board's own current time -
// down to the second (timeinfo.tm_sec), not just the minute. Steps down to "1/2 min" at the 30s
// mark and just holds there (no separate "due"/"Nu" state) - the real board this is modelled on
// doesn't have one, and by the time it would matter the departed-service animation (see its trigger
// in departureBoardLoop()) has already cleared the row for S-tog services anyway. Writes the
// formatted countdown text ("1/2 min"/"1 min"/"2 min"/...) into out.
void sTogCountdownText(const rdService &svc, char *out, size_t outSize) {
  const char *timeStr = isDigit(svc.etd[0]) ? svc.etd : svc.sTime;
  int h=0,m=0;
  sscanf(timeStr,"%d:%d",&h,&m);
  long deltaSec = (long)(h*3600+m*60) - (long)(timeinfo.tm_hour*3600+timeinfo.tm_min*60+timeinfo.tm_sec);
  if (deltaSec < -3600) deltaSec += 86400;   // rolled over past midnight - tomorrow's early departure, not overdue
  if (deltaSec <= 30) {
    strlcpy(out,"1/2 min",outSize);
  } else {
    int mins = (int)((deltaSec + 30) / 60);    // round to nearest whole minute, same as the Letbane board
    snprintf(out,outSize,"%d min",mins);
  }
}

// Same idea as sTogCountdownText() above, but rounds to the nearest HALF minute (e.g. "2 1/2 min")
// instead of a whole one - matching real Copenhagen Metro platform displays, which show this finer
// granularity throughout the countdown, not just as a final floor state. Kept separate from
// sTogCountdownText() rather than changing it in place: that function's whole-minute rounding was a
// deliberate earlier choice ("same as the Letbane board" - see its own comment), so S-tog keeps its
// existing behaviour exactly as-is and only Metro rows get the finer display. "1/2", not the Latin-1
// vulgar-fraction glyph (0xBD): this board's custom fonts only carry the glyphs UK rail signage ever
// needed, not the full Latin-1 set, so a literal "1/2" is what's guaranteed to render in any of them -
// same reasoning as sTogCountdownText()'s own floor text.
void metroCountdownText(const rdService &svc, char *out, size_t outSize) {
  const char *timeStr = isDigit(svc.etd[0]) ? svc.etd : svc.sTime;
  int h=0,m=0;
  sscanf(timeStr,"%d:%d",&h,&m);
  // + svc.sSec: Metro departure times are second-precise (e.g. 08:58:39) - without it every
  // countdown would be off by up to a minute, which matters at half-minute granularity.
  long deltaSec = (long)(h*3600+m*60+svc.sSec) - (long)(timeinfo.tm_hour*3600+timeinfo.tm_min*60+timeinfo.tm_sec);
  if (deltaSec < -3600) deltaSec += 86400;   // rolled over past midnight - tomorrow's early departure, not overdue
  // Nearest 30s step (e.g. 5 steps = 2.5 minutes). Steps of 0 or 1 (i.e. anything up to ~45s) floor
  // to "1/2 min" - including a slightly negative deltaSec, so a service already at/just past its
  // scheduled time never shows "0 min" or a negative value, holding there until the departed-service
  // animation clears the row (see its trigger in departureBoardLoop()).
  long halfMinuteSteps = (deltaSec + 15) / 30;
  if (halfMinuteSteps <= 1) {
    strlcpy(out,"1/2 min",outSize);
  } else if (halfMinuteSteps % 2 == 0) {
    snprintf(out,outSize,"%ld min",halfMinuteSteps/2);
  } else {
    snprintf(out,outSize,"%ld 1/2 min",halfMinuteSteps/2);
  }
}

// Reads one glyph's tight ink box (width, height, x/y-offset) straight from the currently active
// font's raw data - same low-level decode as getGlyphYOffset() above, extended to also capture
// width and x-offset. u8g2's own u8g2_GetGlyphWidth()/getStrWidth() only return the ADVANCE width
// (the cursor step, which includes each character's own built-in side-bearing/spacing) - centring
// a badge letter (see drawLineBadge() below) by that number is why it looked centred for some
// letters and not others: how much of the advance width is "real ink" vs spacing differs per
// letter, so centring the box instead of the box's ink doesn't put the same letters in the same
// visual place.
static bool getGlyphBox(u8g2_t *u, uint16_t encoding, int8_t *outW, int8_t *outH, int8_t *outXoff, int8_t *outYoff) {
  const uint8_t *glyphData = u8g2_font_get_glyph_data(u, encoding);
  if (!glyphData) return false;
  u8g2_font_decode_t decode;
  decode.decode_ptr = glyphData;
  decode.decode_bit_pos = 0;
  *outW = (int8_t)u8g2_font_decode_get_unsigned_bits(&decode, u->font_info.bits_per_char_width);
  *outH = (int8_t)u8g2_font_decode_get_unsigned_bits(&decode, u->font_info.bits_per_char_height);
  *outXoff = u8g2_font_decode_get_signed_bits(&decode, u->font_info.bits_per_char_x);
  *outYoff = u8g2_font_decode_get_signed_bits(&decode, u->font_info.bits_per_char_y);
  return true;
}

// Shared by drawSTogBadge() (cornerRadius=1, a lightly-rounded square/pill) and drawMetroBadge()
// (cornerRadius=size/2, a true circle/stadium) - everything except the corner radius passed to
// drawRBox() at the end is identical between the two styles, including all the ink-centring maths
// below (that doesn't care about the shape it's centred inside). See drawSTogBadge()'s own comment
// for the full reasoning behind each step.
int drawLineBadge(int x, int y, int size, const char *letter, const uint8_t *font, int cornerRadius) {
  const uint8_t *prevFont = u8g2.getU8g2()->font;
  u8g2.setFont(font);
  u8g2_t *u = u8g2.getU8g2();
  // u8g2's own PosTop mode adds font_ref_ascent+1 (not just font_ref_ascent) before handing y off to
  // the glyph decoder - see u8g2_font_calc_vref_top() in u8g2_font.c ("reference pos is one pixel
  // above the upper edge of the reference glyph", then target_y -= height+y_offset from there. This
  // +1 is exactly cancelled out in drawMixedStr()'s yShift (it's a *difference* between two fonts'
  // ascents, so any constant each side shares drops out) which is why that one didn't need it - but
  // it does not cancel here, since this computes an absolute ink position, not a difference. Missing
  // it was a real 1px vertical error in the original version of this centring fix.
  int8_t ascent = u8g2_GetFontAscent(u) + 1;

  // Walk the label (1-2 chars, e.g. "Bx" for the Bx line) building its combined tight ink box, in
  // the same coordinate space u8g2 itself draws in (x=0/y=ascent is where the first glyph's own
  // origin sits) - advancing cursorX by each glyph's real advance width (u8g2_GetGlyphWidth(), not
  // getStrWidth() per character, which - per getMixedStringWidth()'s own comment above - measures
  // whichever character it's called on "tight" as if it were always the last one in the string).
  int cursorX = 0, inkLeft=0, inkRight=0, inkTop=0, inkBottom=0;
  bool any = false;
  for (const char *p = letter; *p; p++) {
    unsigned char c = (unsigned char)*p;
    int8_t w,h,xoff,yoff;
    if (getGlyphBox(u,c,&w,&h,&xoff,&yoff)) {
      int left = cursorX+xoff, right = left+w;
      int bottom = ascent-yoff, top = bottom-h;
      if (!any) { inkLeft=left; inkRight=right; inkTop=top; inkBottom=bottom; any=true; }
      else {
        if (left<inkLeft) inkLeft=left;
        if (right>inkRight) inkRight=right;
        if (top<inkTop) inkTop=top;
        if (bottom>inkBottom) inkBottom=bottom;
      }
    }
    cursorX += u8g2_GetGlyphWidth(u,c);
  }

  // Widen past the square only if the ink actually needs it, so every existing single-letter badge
  // (which already fits comfortably) is completely unaffected - this only ever grows the box.
  const int hPad = 2;
  int inkWidth = any ? inkRight-inkLeft : 0;
  int width = size;
  // cornerRadius<0 means "true circle" (see drawMetroBadge()): the badge must stay exactly size x
  // size, so it never widens - the caller picks a font small enough for the label to fit inside.
  if (cornerRadius >= 0 && inkWidth+hPad*2 > width) width = inkWidth+hPad*2;

  // u8g2's box/corner drawing is strictly 1-bit here - drawRBox()'s corners come from drawDisc(),
  // which (like every u8g2 primitive) writes each pixel fully on or fully off, never partial/dimmed
  // - so "dim" pixels can't come from the fill itself. Clamped to half the shorter side (u8g2's own
  // requirement for drawRBox's radius) so a caller can't request something u8g2 would mis-render.
  if (cornerRadius < 0) {
    // drawDisc(cx,cy,r) covers a (2r+1)-pixel diameter around the centre pixel, so an odd size is a
    // perfectly symmetric circle (an even one would be off-centre by half a pixel).
    u8g2.drawDisc(x+size/2,y+size/2,size/2,U8G2_DRAW_ALL);
  } else {
    int maxRadius = (width<size?width:size)/2;
    int radius = cornerRadius>maxRadius ? maxRadius : cornerRadius;
    u8g2.drawRBox(x,y,width,size,radius);
  }

  int tx = any ? x + (width-inkWidth)/2 - inkLeft : x;
  int ty = any ? y + (size-(inkBottom-inkTop))/2 - inkTop : y;
  u8g2.setDrawColor(0);
  u8g2.drawStr(tx,ty,letter);
  u8g2.setDrawColor(1);
  u8g2.setFont(prevFont);
  return width;
}

// S-tog line-letter badge: a small filled rounded box with the line letter "punched out" in the
// background colour (e.g. a solid square with a black "A" knocked out of the white fill), matching
// the roundel look of Copenhagen's real S-tog line signage. size is the height, and also the width
// for ordinary single-letter lines (A, B, C, E, F, H), which stay perfectly square. A label whose ink
// genuinely doesn't fit that square - currently only the Bx line - widens the badge into a small
// rounded rectangle instead, matching how Copenhagen's own signage shows Bx as a wider pill rather
// than squeezing two letters into the same square as the single-letter lines. Returns the badge's
// actual drawn width, since callers can no longer assume it's always `size`. Saves/restores whatever
// font was active on entry, so it can be called safely from mid-draw in either drawPrimaryService()
// or drawServiceLine(). r=1 keeps a visibly rounded (not sharp-square) corner while leaving the fill
// itself looking solid - see drawLineBadge()'s own comment on why a larger radius reads as gaps at
// this size.
int drawSTogBadge(int x, int y, int size, const char *letter, const uint8_t *font) {
  return drawLineBadge(x,y,size,letter,font,1);
}

// Copenhagen Metro line badge: same construction as drawSTogBadge(), but a true circle rather than a
// lightly-rounded square, matching real Metro signage's round M1/M2/M3/M4 roundels. size should be
// odd (13 on the primary row, 9 on the secondary rows) for a symmetric disc, and the caller's font
// small enough that "M1".."M4" fits inside it - measured from the actual font data: u8g2_font_5x7_tf
// gives a 9x6px label (fits 13), u8g2_font_4x6_tf gives 7x5px (fits 9). The badge never widens. Colour-coding each line (M1 green, M2 yellow, M3
// red, M4 blue on the real signage) isn't possible here - this display is monochrome, not RGB - so
// every line gets the same filled-circle treatment regardless of which one it is; the "M1".."M4" text
// itself is what tells them apart.
int drawMetroBadge(int x, int y, int size, const char *letter, const uint8_t *font) {
  return drawLineBadge(x,y,size,letter,font,-1);
}

// Draw the primary service line
// The Swedish board puts å/ä/ö in the countdown/platform text (and "Inställd"), which the hand-built rail fonts
// don't have - those go through the mixed drawer that borrows the glyphs from a Latin-1 font. Every other mode
// keeps its plain, faster path exactly as before.
static int boardTextWidth(const char *text, const uint8_t *accentFont) {
  return isSwedishBoard() ? getMixedStringWidth(text,accentFont) : getStringWidth(text);
}
static void boardDrawText(int x, int y, const char *text, const uint8_t *accentFont) {
  if (isSwedishBoard()) drawMixedStr(x,y,text,accentFont); else u8g2.drawStr(x,y,text);
}

void drawPrimaryService(bool showVia) {
  int destPos;
  char clipDestination[MAXLOCATIONSIZE+5];
  char etd[16];
  char plat[14]; // was 9 - fits "Spor "/"Plat " (5) + up to 7 platform chars (e.g. Kobenhavn H's
                  // S-tog "11-12" ranges) + null

  setTallFont();
  // Widened 2px on top vs. this row's nominal bounds: with the destination scroller's clip window
  // now spanning the full screen height (see the comment at its call below), nothing stops a glyph
  // that renders above LINE1 (confirmed for u8g2_font_6x13_tf's Ø, which sits 2px above LINE1) from
  // actually being drawn there - this just makes sure it also reliably gets cleared again on the
  // next redraw, rather than leaving a ghost if the next value drawn doesn't reach that high.
  blankArea(0,LINE1-2,256,LINE2-LINE1+2);
  bool sTogStyle = useSTogStyle(0);
  bool metroStyle = useMetroStyle(0);
  bool badgeStyle = sTogStyle || metroStyle;
  if (badgeStyle) {
    const char *label = station.service[0].via[0]?station.service[0].via:"?";
    int badgeW = metroStyle ? drawMetroBadge(0,LINE1-1,13,label,u8g2_font_5x7_tf)
                             : drawSTogBadge(0,LINE1-1,12,label,u8g2_font_6x13B_tf);
    destPos = badgeW+4;
  } else {
    destPos = u8g2.drawStr(0,LINE1-1,station.service[0].sTime) + 6;
  }
  if (badgeStyle && !station.service[0].isCancelled) {
    if (metroStyle) metroCountdownText(station.service[0],etd,sizeof(etd));
    else sTogCountdownText(station.service[0],etd,sizeof(etd));
  } else if (isDigit(station.service[0].etd[0])) sprintf(etd,"Forventet %s",station.service[0].etd);
  else strcpy(etd,station.service[0].etd);
  int etdWidth = boardTextWidth(etd,u8g2_font_6x13_tf) + (etd[strlen(etd)-1]=='1'?1:0);
  boardDrawText(SCREEN_WIDTH - etdWidth,LINE1-1,etd,u8g2_font_6x13_tf);
  int spaceAvailable = SCREEN_WIDTH - destPos - etdWidth - 6;

  if (station.platformAvailable && station.service[0].platform[0] && station.service[0].serviceType == TRAIN && !hidePlatform) {
    sprintf(plat,isSwedishBoard()?"Sp\xE5r %.7s":"Spor %.7s",station.service[0].platform);
    int platWidth = boardTextWidth(plat,u8g2_font_6x13_tf) + (plat[strlen(plat)-1]=='1'?1:0);;
    boardDrawText(SCREEN_WIDTH - etdWidth - platWidth - 7,LINE1-1,plat,u8g2_font_6x13_tf);
    spaceAvailable-=(platWidth+7);
  }

  // badgeStyle rows (S-tog or Metro) already show the line letter permanently in the badge, so the
  // via-toggle (which for DK Rail shows the service's line/train-number label, e.g. "A" or
  // "ICL 50018") would just be redundant - always show the destination for those rows regardless of
  // showVia.
  if (showVia && !badgeStyle) strcpy(clipDestination,station.service[0].via);
  else {
    strcpy(clipDestination,station.service[0].destination);
    if (station.service[0].serviceType == BUS) strcat(clipDestination," ~");  // Add bus icon to destination
  }
  // Separate scroll state for "via" vs destination - drawPrimaryService() toggles between the two
  // every few seconds (see viaTimer in departureBoardLoop()), and since that's a genuine content
  // change each time, sharing one state between them was resetting the animation back to the start
  // on every single toggle - long enough that a long destination never had time to visibly move
  // before being cut back to square one, which read as permanently stuck/truncated.
  //
  // clipTop/clipBottom deliberately span the full screen height here, not just this row's own
  // bounds: several attempts at a tight vertical clip for this specific row (LINE1..LINE2) all
  // produced a much smaller visible window than the maths predicted - something about this
  // particular row/font/baseline combination doesn't behave the way the other rows' tight clips do,
  // and it's not worth another guess. The only thing actually needed here is the horizontal bound
  // (stop the scrolling text overlapping the time/track text), so give it the whole vertical range
  // and let it be genuinely unconstrained on that axis rather than wrong.
  drawScrollingDestination(showVia?primaryViaScroll:primaryDestScroll,clipDestination,destPos,LINE1-1,spaceAvailable,u8g2_font_6x13_tf,0,SCREEN_HEIGHT);
  // Set font back to standard
  setSmallFont();
}

// Draw the secondary service line
void drawServiceLine(int line, int y) {
  char clipDestination[MAXLOCATIONSIZE+5];
  char ordinal[5];
  char plat[14]; // was 9 - see the matching comment in drawPrimaryService()
  int destPos;

  sprintf(ordinal,"%d. ",line+1);

  setSmallFont();
  blankArea(0,y,256,9);

  if (line<station.numServices) {
    bool sTogStyle = useSTogStyle(line);
    bool metroStyle = useMetroStyle(line);
    bool badgeStyle = sTogStyle || metroStyle;
    if (badgeStyle) {
      // Badge replaces the scheduled time (kept alongside the ordinal, if shown, so it's still
      // clear this is the 2nd/3rd upcoming departure) - see the matching comment in
      // drawPrimaryService() for why the badge/countdown style only applies per-row.
      int badgeX = 0;
      if (!hideOrdinals) {
        u8g2.drawStr(0,y-1,ordinal);
        badgeX = 21;
      }
      const char *label = station.service[line].via[0]?station.service[line].via:"?";
      int badgeW = metroStyle ? drawMetroBadge(badgeX,y-1,9,label,u8g2_font_4x6_tf)
                               : drawSTogBadge(badgeX,y-1,9,label,u8g2_font_6x10_tf);
      destPos = badgeX+badgeW+4;
    } else if (hideOrdinals) {
      destPos = u8g2.drawStr(0,y-1,station.service[line].sTime) + 6;
    } else {
      u8g2.drawStr(0,y-1,ordinal);
      destPos = u8g2.drawStr(21,y-1,station.service[line].sTime) + 25;
    }
    char etd[16];
    if (badgeStyle && !station.service[line].isCancelled) {
      if (metroStyle) metroCountdownText(station.service[line],etd,sizeof(etd));
      else sTogCountdownText(station.service[line],etd,sizeof(etd));
    } else if (isDigit(station.service[line].etd[0])) sprintf(etd,"Forventet %s",station.service[line].etd);
    else strcpy(etd,station.service[line].etd);
    int etdWidth = boardTextWidth(etd,u8g2_font_6x10_tf) + (etd[strlen(etd)-1]=='1'?1:0);
    boardDrawText(SCREEN_WIDTH - etdWidth,y-1,etd,u8g2_font_6x10_tf);
    int spaceAvailable = SCREEN_WIDTH - destPos - etdWidth - 6;

    if (station.platformAvailable && !hidePlatform && station.service[line].platform[0] && station.service[line].serviceType == TRAIN) {
      sprintf(plat,isSwedishBoard()?"Sp\xE5r %.7s":"Spor %.7s",station.service[line].platform);
      int platWidth = boardTextWidth(plat,u8g2_font_6x10_tf) + (plat[strlen(plat)-1]=='1'?1:0);
      boardDrawText(SCREEN_WIDTH - etdWidth - platWidth - 7,y-1,plat,u8g2_font_6x10_tf);
      spaceAvailable-=(platWidth+7);
    }
    strcpy(clipDestination,station.service[line].destination);
    if (station.service[line].serviceType == BUS) strcat(clipDestination," \x86"); // Add bus icon
    // LINE2 (the static 2nd departure in noScrolling mode) and LINE3 (the rotating "other
    // departures" slot) each get their own scroll state so their animations don't clash.
    drawScrollingDestination(y==LINE2?line2DestScroll:line3DestScroll,clipDestination,destPos,y-1,spaceAvailable,u8g2_font_6x10_tf,y,y+9);
  } else {
    if (weatherMsg[0] && line==station.numServices) {
      // We're showing the weather
      centreText(weatherMsg,y-1);
    } else if (isSwedishBoard() && line==station.numServices+(weatherMsg[0]?1:0)) {
      // Trafiklab's licence (CC BY 4.0) asks for attribution wherever its data is shown.
      centreMixedText("Data fr\xE5n Trafiklab.se",y-1,u8g2_font_6x10_tf);
    }
    // No attribution shown here - Rejseplanen has no attribution requirement, and this board is
    // Danish-only (see MODE_DKRAIL/MODE_STOG/MODE_METRO, the only modes that ever draw this row).
  }
}

// Is this scrolling message line the "Stopper ved" (calling points) message?
bool isCallingMessage(const char* msg) {
  return strncmp("Stopper",msg,7)==0 || strncmp("Stannar",msg,7)==0;
}

// Forward declaration - defined further down, needed here for the "originates here" message below.
static bool containsCaseInsensitive(const char* haystack, const char* needle);

// Builds the primary service's scrolling message set (cancellation notice, delay reason, "Stopper
// ved" calling-at list, "starts here" notice) into line2[]/numMessages from station's current
// state - assumes station.numServices>0 (caller's job to check) and starts from numMessages=0
// (caller's job to reset first if reusing an already-populated numMessages, e.g. drawStationBoard()
// resets it itself at its own top before this ever runs there).
//
// Factored out of drawStationBoard() so the promotion code in departureBoardLoop() (when a train
// departs and the next one gets promoted into position [0]) can rebuild JUST the message set
// without a full board redraw - it already does its own narrower, targeted redraw of the primary
// service line itself (drawPrimaryService()) rather than calling drawStationBoard() wholesale.
// Before this existed, that promotion code updated station.calling/callingKnown directly but never
// touched line2[]/numMessages at all, so the visible "Stopper ved" message stayed exactly whatever
// it was before the promotion (typically blank, cleared by the departed-train animation) until the
// next full drawStationBoard() call from a regular fetch cycle happened to land - which the S-tog
// line+direction cache made worse, not better: callingKnown becomes true immediately from a cache
// hit, so the reactive-refetch-when-blank trigger a few lines below never fires either, meaning nothing
// ever prompted a fresh drawStationBoard() call soon enough to fix it.
void buildServiceMessages() {
  if (station.service[0].isCancelled) {
    // This train is cancelled - there's no calling-at list for it, so show Rejseplanen's own
    // reason if it gave one, otherwise a generic cancellation notice rather than leaving this
    // line blank.
    if (station.serviceMessage[0]) {
      strcpy(line2[0],station.serviceMessage);
    } else {
      if (isSwedishBoard()) strcpy(line2[0],"Denna avg\xE5ng \xE4r inst\xE4lld. Se informationsskyltarna f\xF6r mer information.");
      else strcpy(line2[0],"Denne afgang er aflyst. Se sk\xE6rmene for yderligere info.");
    }
    numMessages=1;
  } else {
    // The train is not cancelled
    if (station.service[0].isDelayed && station.serviceMessage[0]) {
      // The train is delayed and there's a reason
      strcpy(line2[0],station.serviceMessage);
      numMessages++;
    }
    if (station.calling[0]) {
      // Add the calling stops message
      sprintf(line2[numMessages],isSwedishBoard()?"Stannar vid: %s":"Stopper ved: %s",station.calling);
      numMessages++;
    }
    if (station.splitInfo[0]) {
      // "Fra Fredericia St. køres som ICL 31 mod Aalborg Lufthavn St." - a train that splits into
      // separate portions partway along its route (see rejseplanenClient's rjDirectionSegment for
      // how this is worked out) - shown as its own message right after "Stopper ved" per user request,
      // not folded into the calling-at text itself.
      strcpy(line2[numMessages],station.splitInfo);
      numMessages++;
    }
    // No "This service starts here"/"This service originated at Y." message any more (removed
    // per user request - it didn't carry any actionable information for a departure board, and
    // was taking up a message slot that "Stopper ved" would otherwise get more airtime in).
  }
}

// Draw the initial Departures Board
void drawStationBoard() {
  if (showClockNoServices && station.numServices == 0) {
    if (!noServiceClockIsActive) firstLoad = true;
    noServiceClockIsActive = true;
  } else { 
    if (noServiceClockIsActive) firstLoad = true;
    noServiceClockIsActive = false;
  }
  numMessages=0;
  if (firstLoad) {
    // Clear the entire screen for the first load since boot up/wake from sleep
    u8g2.clearBuffer();
    configDayNight();
    firstLoad=false;
    line3Service = noScrolling ? 1 : 0;
  } else {
    // Clear the top two lines
    blankArea(0,LINE0,256,LINE2-1);
  }

  msgLine = LINE2;
  msgMargin = 0;
  msgWidth = SCREEN_WIDTH;

  if (!noServiceClockIsActive) {
    drawStationHeader(locationName,callingStation,locationFilter,nrTimeOffset);

    // Draw the primary service line
    isShowingVia=false;
    viaTimer=millis()+300000;  // effectively don't check for via
    if (station.numServices) {
      drawPrimaryService(false);
      if (station.service[0].via[0]) viaTimer=millis()+4000;
      buildServiceMessages();

      if (noScrolling && station.numServices>1) {
        drawServiceLine(1,LINE2);
      }
    } else {
      blankArea(0,LINE2,256,LINE4-LINE2);
      setTallFont();
      if (isSwedishBoard()) centreMixedText("Det finns inga planerade avg\xE5ngar fr\xE5n denna station.",LINE1-1,u8g2_font_6x13_tf);
      else centreText("Der er ingen planlagte afgange fra denne station.",LINE1-1);
    }
  } else {
    msgLine = LINE4;
    if (schedulerActive || carouselActive) {
      u8g2.setFont(NatRailSmall9); // these are icon glyphs from the custom font, not Danish text - never swap this one
      if (schedulerActive) {
        u8g2.drawStr(0,LINE4,"\x87");
        msgMargin = 11;
      } else if (carouselActive) {
        u8g2.drawStr(0,LINE4-1,"\x88");
        msgMargin = 12;
      }
      msgWidth = SCREEN_WIDTH - msgMargin;
    }
  }

  // Check if RSS should be inserted before nrcc messages
  if (rssEnabled && rssPriority && rssMessage[0]) {
    strcpy(line2[numMessages++],rssMessage);
  }

  // Add any nrcc messages
  for (int i=0;i<messages.numMessages;i++) {
    strcpy(line2[numMessages],messages.messages[i]);
    numMessages++;
  }

  // Check if RSS should be added after nrcc messages
  if (rssEnabled && !rssPriority && rssMessage[0]) {
    strcpy(line2[numMessages++],rssMessage);
  }

  // Setup for the first message to rollover to
  isScrollingStops=false;
  currentMessage=numMessages-1;

  setSmallFont();
  u8g2.sendBuffer();
}

void updateRailDepartures() {
  if (boardMode == MODE_SE_METRO) { if (trafiklabClient *c = tl()) c->loadDepartures(&station,&messages); }
  else rejseplanenData.loadDepartures(&station,&messages);
  emptyEventLoaded = station.numServices;
  // Rejseplanen doesn't always retire a service from its own departureBoard response as promptly as
  // a normal train clears in real life - a cancelled one in particular can keep being returned well
  // after it already played its departed-train animation here. The fingerprint guard on that
  // animation correctly stops it firing a second time for the exact same departure, but with nothing
  // else in place that just meant it sat there looking like a normal, still-upcoming entry instead -
  // silently drop it again (and anything else sharing its fingerprint) rather than display it.
  bool droppedRepeat = false;
  while (station.numServices && trainDepartedFingerprint[0]) {
    char fp[320];
    snprintf(fp,sizeof(fp),"%s|%s|%s",station.service[0].sTime,station.service[0].destination,station.service[0].serviceID);
    if (strcmp(fp,trainDepartedFingerprint)!=0) break;
    promoteNextService();
    droppedRepeat = true;
  }
  if (droppedRepeat) {
    // station.calling/origin still describe the entry just dropped above, not whatever's primary
    // now - same reasoning as the departed-train animation's own promotion (see there). callingKnown
    // must be cleared too, so drawStationBoard() shows neither the (now-wrong) calling-at text nor a
    // false "starts here" - it genuinely doesn't know either way yet for whatever's primary now.
    // nextCalling/nextCallingKnown are invalidated too - loadDepartures() (above) had already
    // populated them fresh for whatever was in position [1] at fetch time, but the drop above may
    // have shifted the array since, so they no longer reliably describe the current position [1]
    // either. This is a rare path (Rejseplanen re-returning an already-animated repeat), so simplicity
    // wins over trying to salvage the pre-fetch here - the next cycle will just re-pre-fetch normally.
    station.calling[0] = '\0';
    station.origin[0] = '\0';
    station.splitInfo[0] = '\0';
    station.callingKnown = false;
    station.nextCalling[0] = '\0';
    station.nextOrigin[0] = '\0';
    station.nextSplitInfo[0] = '\0';
    station.nextCallingKnown = false;
    // Tog mode keeps every departure's stops from the board response - see restoreStopsFromBoardBuffer().
    restoreStopsFromBoardBuffer();
  }
  lastDataLoadTime = millis();
  noDataLoaded = false; noDataFailureStreak = 0;
  dataLoadSuccess++;
}

void waitForFirstLoad() {
  // Wait for the first data load
  while (!fetchComplete) {
    delay(250);
    if (startupProgressPercent<95) {
      startupProgressPercent+=5;
      drawProgressBar(startupProgressPercent);
    }
  }
  drawProgressBar(100);
}

/*
 *
 * London Underground Board
 *
 */

// Draw the TfL clock (if the time has changed)
bool drawCurrentTimeUG() {
  if (boardMode == MODE_LETBANE) {
    // Letbane footer: a rule across the whole display with the clock under it, HH:MM, right-aligned, in the same
    // font and size as the departure rows (7px digits). Only the minute is shown, so it is redrawn when the minute
    // changes - or when a full redraw cleared the screen, which resets displayedTime (see drawUndergroundBoard()).
    // The rule is redrawn with it, which also restores any part of it that the data-update icon covered.
    if (strncmp(displayedTime,currentTime,5) == 0 && displayedTime[0]) return false;
    char hhmm[6];
    strlcpy(hhmm,currentTime,sizeof(hhmm));
    setTubeFont();   // the Letbane row font - see its comment
    // Put the digits' bottom edge on the last row of the screen, from the font's own metrics (the same ink
    // arithmetic drawLineBadge() uses), instead of guessing at the font's reference position.
    int y = ULINE4;
    {
      u8g2_t *u = u8g2.getU8g2();
      int8_t gw,gh,gx,gy;
      if (getGlyphBox(u,'0',&gw,&gh,&gx,&gy)) y = SCREEN_HEIGHT - (u8g2_GetFontAscent(u)+1) + gy;
    }
    int x = SCREEN_WIDTH - u8g2.getStrWidth(hhmm);
    blankArea(SCREEN_WIDTH-48,LETBANE_RULE_Y+2,48,SCREEN_HEIGHT-(LETBANE_RULE_Y+2));
    u8g2.drawHLine(0,LETBANE_RULE_Y,SCREEN_WIDTH);
    u8g2.drawStr(x,y,hhmm);
    u8g2.updateDisplayArea(0,6,32,2);
    strcpy(displayedTime,currentTime);
    setTubeFont();
    if (dateEnabled && timeinfo.tm_mday!=dateDay) {
      drawStationHeader(locationName,"",locationFilter,0);
      u8g2.sendBuffer();  // Just refresh on new date
      setTubeFont();
    }
    return true;
  }
  if (strcmp(displayedTime,currentTime)) {
    u8g2.setFont(UndergroundClock8);
    blankArea(99,ULINE4,58,8);
    u8g2.drawStr(99,ULINE4-1,currentTime);
    u8g2.updateDisplayArea(12,7,8,1);
    strcpy(displayedTime,currentTime);
    setTubeFont();

    if (dateEnabled && timeinfo.tm_mday!=dateDay) {
      drawStationHeader(locationName,"",locationFilter,0);
      u8g2.sendBuffer();  // Just refresh on new date
      setTubeFont();
    }
    return true;
  } else {
    return false;
  }
}

// How many seconds ago the Letbane departure at index idx left (negative = still to come). Measured against the
// same time the row counts down to - the real-time time when there is one, otherwise the timetable time - so a
// delayed tram is not treated as gone while it is still due. Letbane times carry no seconds, so a departure is
// taken to leave at the start of its minute.
static long letbaneSecondsSinceDeparture(int idx) {
  const char *timeStr = isDigit(station.service[idx].etd[0]) ? station.service[idx].etd : station.service[idx].sTime;
  int h=0, m=0;
  sscanf(timeStr,"%d:%d",&h,&m);
  long deltaSec = (long)(h*3600+m*60) - (long)(timeinfo.tm_hour*3600+timeinfo.tm_min*60+timeinfo.tm_sec);
  if (deltaSec < -3600) deltaSec += 86400;   // rolled over past midnight - tomorrow's early departure, not one that left
  return -deltaSec;
}

// A Letbane departure comes off the board LETBANE_DROP_AFTER_SEC seconds after its departure time, instead of
// blinking "1 min" until the next refresh happens to stop returning it (which, at the refresh interval, could be
// minutes). The list is in time order, so only the front needs checking. Returns whether anything was removed.
#define LETBANE_DROP_AFTER_SEC 60
static bool dropDepartedLetbane() {
  bool dropped = false;
  while (station.numServices && letbaneSecondsSinceDeparture(0) >= LETBANE_DROP_AFTER_SEC) {
    promoteNextService();
    dropped = true;
  }
  if (dropped) station.origin[0] = '\0';   // described the tram that just left
  return dropped;
}

void updateArrivals() {
  rejseplanenData.loadDepartures(&station,&messages);
  if (boardMode == MODE_LETBANE) dropDepartedLetbane();   // a fresh list may still carry one that has just left
  lastDataLoadTime = millis();
  noDataLoaded = false; noDataFailureStreak = 0;
  dataLoadSuccess++;
}

void drawUndergroundService(int serviceId, int y, bool isShowingCurrentLocation = false) {
  char serviceData[4+MAXLOCATIONSIZE];
  int usedSpace = 4;

  setTubeFont();
  // This row's own 13 pixel rows: the one above the text (a borrowed accent can rise a pixel) down through the
  // descenders - and no further, or it would wipe the descenders of the row above.
  blankArea(0,y-1,256,13);
  const int ty = y - 1 + LETBANE_DY;   // where the text is drawn - see LETBANE_DY

  if (serviceId < station.numServices) {
    // Rejseplanen doesn't provide a "seconds/minutes to arrival" countdown like TfL, so compute an
    // approximate one from the (possibly realtime) clock time vs. the board's own current time.
    const char *timeStr = isDigit(station.service[serviceId].etd[0]) ? station.service[serviceId].etd : station.service[serviceId].sTime;
    int svcH=0, svcM=0;
    sscanf(timeStr, "%d:%d", &svcH, &svcM);
    int delta = (svcH*60+svcM) - getTimeInMinutes();
    if (delta < -60) delta += 1440;      // rolled over past midnight
    else if (delta < 0) delta = 0;       // small negative from clock drift/refresh lag - treat as due now

    char letbaneTime[8];
    sprintf(letbaneTime,"%d min",delta<1?1:delta); // never show 0/"Nu" - floor the display at "1 min"
    int timeWidth = getStringWidth(letbaneTime);
    // Blink the time (500ms on/off) once it's due or arriving within a minute, to draw the eye to it
    bool blinkVisible = (delta > 1) || ((millis()/500) % 2 == 0);
    if (blinkVisible) u8g2.drawStr(SCREEN_WIDTH-timeWidth,ty,letbaneTime);
    usedSpace += timeWidth + 8;

    if (isShowingCurrentLocation) sprintf(serviceData,"%d %s",serviceId+1,station.origin);
    else sprintf(serviceData,"%d %s",serviceId+1,station.service[serviceId].destination);
    // A name that doesn't fit is cut and ends in "...". Measured and drawn with the borrowed-accent routines, since the
    // row font itself is ASCII only.
    if (getMixedStringWidth(serviceData,LETBANE_ACCENT) > SCREEN_WIDTH-usedSpace) {
      const int ellipsisW = getStringWidth("...");
      while (serviceData[0] && getMixedStringWidth(serviceData,LETBANE_ACCENT) > SCREEN_WIDTH-usedSpace-ellipsisW-2) {
        serviceData[strlen(serviceData)-1] = '\0';
      }
      if (serviceData[strlen(serviceData)-1] == ' ') serviceData[strlen(serviceData)-1] = '\0'; // remove any trailing space
      strcat(serviceData,"...");
    }
    drawMixedStr(0,ty,serviceData,LETBANE_ACCENT);
  }
}

// Draw/update the Underground Arrivals Board
void drawUndergroundBoard() {
  if (line3Service==0) line3Service=1;
  attributionScrolled=false;
  if (firstLoad) {
    // Clear the entire screen for the first load since boot up/wake from sleep
    u8g2.clearBuffer();
    configDayNight();
    firstLoad=false;
    displayedTime[0] = '\0';   // the footer (rule + clock) went with the buffer - have drawCurrentTimeUG() put it back
  } else {
      // Clear the top three lines
      blankArea(0,ULINE0,256,ULINE3-1);
  }
  drawStationHeader(locationName,"","",0);

  if (station.boardChanged) {
    isShowingVia = false;
    if (station.origin[0]) viaTimer=millis()+6000; else viaTimer=millis()+300000;
    // prepare to scroll up primary services
    scrollPrimaryYpos = 11;
    isScrollingPrimary = true;
    // reset line3
    line3Service = 99;
    prevScrollStopsLength = 0;
    currentMessage=99;
    blankArea(0,ULINE3-1,256,13);
    serviceTimer=0;
  } else {
    // Draw the primary service line(s)
    if (station.numServices) {
      drawUndergroundService(0,ULINE1);
      if (station.numServices>1) drawUndergroundService(1,ULINE2);
    } else {
      setTubeFont();
      centreText("Der er ingen planlagte afgange fra denne station.",ULINE1-1+LETBANE_DY);
    }
  }

  numMessages = 0;

  // Add weather message if enabled and available
  if (weatherEnabled && weatherMsg[0]) {
    strcpy(line2[numMessages],weatherMsg);
    numMessages++;
  }

  // Check if RSS should be inserted before TfL messages
  if (rssEnabled && rssPriority && rssMessage[0] && !noScrolling) {
    strcpy(line2[numMessages],rssMessage);
    numMessages++;
  }

  // Add any TfL messages
  for (int i=0;i<messages.numMessages;i++) {
    strcpy(line2[numMessages],messages.messages[i]);
    numMessages++;
  }

  // Check if RSS should be added after TfL messages
  if (rssEnabled && !rssPriority && rssMessage[0] && !noScrolling) {
    strcpy(line2[numMessages],rssMessage);
    numMessages++;
  }

  u8g2.sendBuffer();
}

/*
 *
 * Bus Departures Board
 *
 */
void drawBusService(int serviceId, int y, int destPos) {
  char clipDestination[MAXLOCATIONSIZE];
  char etd[16];

  if (serviceId < station.numServices) {
    setSmallFont();
    blankArea(0,y,256,9);

    drawMixedStr(0,y-1,station.service[serviceId].via,u8g2_font_6x10_tf);
    int etdWidth = 25;
    if (isDigit(station.service[serviceId].etd[0])) {
      sprintf(etd,"Forventet %s",station.service[serviceId].etd);
      etdWidth = getStringWidth(etd)+6;
    } else if (station.service[serviceId].etd[0]) {
      // "Aflyst"/"Rettidig" - show the Danish status word rather than falling back to sTime
      strcpy(etd,station.service[serviceId].etd);
      etdWidth = getStringWidth(etd)+6;
    } else strcpy(etd,station.service[serviceId].sTime);
    u8g2.drawStr(SCREEN_WIDTH - etdWidth,y-1,etd);

    // work out if we need to clip the destination
    strcpy(clipDestination,station.service[serviceId].destination);
    int spaceAvailable = SCREEN_WIDTH - destPos - etdWidth - 6;
    if (getMixedStringWidth(clipDestination,u8g2_font_6x10_tf) > spaceAvailable) {
      while (getMixedStringWidth(clipDestination,u8g2_font_6x10_tf) > spaceAvailable - 17) {
        clipDestination[strlen(clipDestination)-1] = '\0';
      }
      // check if there's a trailing space left
      if (clipDestination[strlen(clipDestination)-1] == ' ') clipDestination[strlen(clipDestination)-1] = '\0';
      strcat(clipDestination,"...");
    }
    drawMixedStr(destPos,y-1,clipDestination,u8g2_font_6x10_tf);
  }
}

// Draw/update the Bus Departures Board
void drawBusDeparturesBoard() {

  if (line3Service==0) line3Service=1;
  if (firstLoad) {
    // Clear the entire screen for the first load since boot up/wake from sleep
    u8g2.clearBuffer();
    configDayNight();
    firstLoad=false;
  } else {
      // Clear the top three lines
      blankArea(0,ULINE0,256,ULINE3-1);
  }
  drawStationHeader(locationName,"",locationFilter,0);

  if (station.boardChanged) {
    // prepare to scroll up primary services
    scrollPrimaryYpos = 11;
    isScrollingPrimary = true;
    // reset line3
    if (station.numServices>2) {
      line3Service=2;
    } else {
      line3Service=99;
    }
    currentMessage = -1;
    blankArea(0,ULINE3,256,11);
    serviceTimer=0;
  } else {
    // Draw the primary service line(s)
    if (station.numServices) {
      drawBusService(0,ULINE1,busDestX);
      if (station.numServices>1) drawBusService(1,ULINE2,busDestX);
    } else {
      u8g2.setFont(NatRailSmall9);
      centreText("Der er ingen planlagte afgange fra dette stoppested.",ULINE1-1);
    }
  }
  u8g2.sendBuffer();
}

void updateBusDepartures() {
  rejseplanenData.loadDepartures(&station,&messages);
  lastDataLoadTime = millis();
  noDataLoaded = false; noDataFailureStreak = 0;
  dataLoadSuccess++;
  // Work out the max column size for service numbers
  busDestX=0;
  setSmallFont(); // must match drawBusService()'s font, or the column width measurement will be wrong
  for (int i=0;i<station.numServices;i++) {
    int svcWidth = getStringWidth(station.service[i].via);
    busDestX = (busDestX > svcWidth) ? busDestX : svcWidth;
  }
  busDestX+=5;
  // Rejseplanen has no attribution requirement (and the user asked for it removed), so DK Bus
  // only ever shows the weather message, if any.
  if (weatherEnabled && weatherMsg[0]) {
    strcpy(line2[0],weatherMsg);
    messages.numMessages=1;
  } else {
    messages.numMessages=0;
  }
}

/*
 * Web GUI functions
 */

// Helper function for returning text status messages
void sendResponse(int code, String msg, AsyncWebServerRequest *request) {
  request->send(code,contentTypeText,msg);
}

// Return the correct MIME type for a file name
String getContentType(String filename) {
  if (filename.endsWith(".htm")) {
    return "text/html";
  } else if (filename.endsWith(".html")) {
    return "text/html";
  } else if (filename.endsWith(".css")) {
    return "text/css";
  } else if (filename.endsWith(".js")) {
    return "application/javascript";
  } else if (filename.endsWith(".png")) {
    return "image/png";
  } else if (filename.endsWith(".gif")) {
    return "image/gif";
  } else if (filename.endsWith(".jpg")) {
    return "image/jpeg";
  } else if (filename.endsWith(".ico")) {
    return "image/x-icon";
  } else if (filename.endsWith(".xml")) {
    return "text/xml";
  } else if (filename.endsWith(".pdf")) {
    return "application/x-pdf";
  } else if (filename.endsWith(".zip")) {
    return "application/x-zip";
  } else if (filename.endsWith(".json")) {
    return "application/json";
  } else if (filename.endsWith(".gz")) {
    return "application/x-gzip";
  } else if (filename.endsWith(".svg")) {
    return "image/svg+xml";
  } else if (filename.endsWith(".webp")) {
    return "image/webp";
  }
  return "text/plain";
}

// Stream a file from the file system
bool handleStreamFile(String filename, AsyncWebServerRequest *request) {
  if (LittleFS.exists(filename)) {
    String contentType = getContentType(filename);
    request->send(LittleFS,filename,contentType);
    return true;
  } else return false;
}

// Stream a file stored in flash (default graphics are now included in the firmware image)
void handleStreamFlashFile(String filename, const uint8_t *filedata, size_t contentLength, AsyncWebServerRequest *request) {
  String contentType = getContentType(filename);
  AsyncWebServerResponse *response = request->beginResponse(200, contentType, filedata, contentLength);
  response->addHeader("Cache-Control", "public,max-age=3600,s-maxage=3600");
  request->send(response);
}

void handleStreamGzipFlashFile(String filename, const uint8_t *filedata, size_t contentLength, AsyncWebServerRequest *request) {
  String contentType = getContentType(filename);
  AsyncWebServerResponse *response = request->beginResponse(200, contentType, filedata, contentLength);
  response->addHeader("Content-Encoding", "gzip");
  request->send(response);
}

/*
 * Expose the file system via the Web GUI with some basic functions for directory browsing, file reading and deletion.
 */

// Return storage information
String getFSInfo() {
  char info[70];

  sprintf(info,"Total: %d bytes, Used: %d bytes\n",LittleFS.totalBytes(), LittleFS.usedBytes());
  return String(info);
}

// Send a basic directory listing to the browser
void handleFileList(AsyncWebServerRequest *request) {
  String path;
  if (!request->hasParam("dir")) path="/"; else path = request->getParam("dir")->value();
  File root = LittleFS.open(path);

  String output="<html><body style=\"font-family:Helvetica,Arial,sans-serif\"><h2>Departures Board File System</h2>";
  if (!root) {
    output+="<p>Failed to open directory</p>";
  } else if (!root.isDirectory()) {
    output+="<p>Not a directory</p>";
  } else {
    output+="<table>";
    File file = root.openNextFile();
    while (file) {
      output+="<tr><td>";
      if (file.isDirectory()) {
        output+="[DIR]</td><td><a href=\"/rmdir?f=" + String(file.path()) + "\" title=\"Delete\">X</a></td><td><a href=\"/dir?dir=" + String(file.path()) + "\">" + String(file.name()) + "</a></td></tr>";
      } else {
        output+=String(file.size()) + "</td><td><a href=\"/del?f="+ String(file.path()) + "\" title=\"Delete\">X</a></td><td><a href=\"/cat?f=" + String(file.path()) + "\">" + String(file.name()) + "</a></td></tr>";
      }
      file = root.openNextFile();
    }
  }

  output += "</table><br>";
  output += getFSInfo() + "<p><a href=\"/upload\">Upload</a> a file</p></body></html>";
  request->send(200,contentTypeHtml,output);
}

// Stream a file to the browser
void handleCat(AsyncWebServerRequest *request) {
  if (request->hasParam("f")) {
    String filename = request->getParam("f")->value();
    handleStreamFile(filename,request);
  } else sendResponse(404,"Not found",request);
}

// Delete a file from the file system
void handleDelete(AsyncWebServerRequest *request) {
  if (request->hasParam("f")) {
    String filename = request->getParam("f")->value();
    if (LittleFS.remove(filename)) {
      // Successfully removed go back to directory listing
      request->redirect("/dir");
    } else sendResponse(400,"Failed to delete file",request);
  } else sendResponse(404,"Not found",request);
}

// Format the file system
void handleFormatFFS(AsyncWebServerRequest *request) {
  String message;

  if (LittleFS.format()) {
    message="File System was successfully formatted\n\n";
    message+=getFSInfo();
  } else message="File System could not be formatted!";
  sendResponse(200,message,request);
}

/*
 * Web GUI handlers
 */

// Fallback function for browser requests
void handleNotFound(AsyncWebServerRequest *request) {
  if ((LittleFS.exists(request->url())) && (request->method() == HTTP_GET)) handleStreamFile(request->url(),request);
  else if (request->url() == "/keys.htm") handleStreamGzipFlashFile(request->url(), keyshtm, sizeof(keyshtm),request);
  else if (request->url() == "/index.htm") handleStreamGzipFlashFile(request->url(), indexhtm, sizeof(indexhtm),request);
  else if (request->url() == "/editrss.htm") handleStreamGzipFlashFile(request->url(), editrsshtm, sizeof(editrsshtm),request);
  else if (request->url() == "/nrelogo.webp") handleStreamFlashFile(request->url(), nrelogo, sizeof(nrelogo),request);
  else if (request->url() == "/rdglogo.webp") handleStreamFlashFile(request->url(), rdglogo, sizeof(nrelogo),request);
  else if (request->url() == "/tfllogo.webp") handleStreamFlashFile(request->url(), tfllogo, sizeof(tfllogo),request);
  else if (request->url() == "/btlogo.webp") handleStreamFlashFile(request->url(), btlogo, sizeof(btlogo),request);
  else if (request->url() == "/tube.webp") handleStreamFlashFile(request->url(), tubeicon, sizeof(tubeicon),request);
  else if (request->url() == "/nr.webp") handleStreamFlashFile(request->url(), nricon, sizeof(nricon),request);
  else if (request->url() == "/ibus.webp") handleStreamFlashFile(request->url(), ibus, sizeof(ibus),request);
  else if (request->url() == "/irail.webp") handleStreamFlashFile(request->url(), irail, sizeof(irail),request);
  else if (request->url() == "/itube.webp") handleStreamFlashFile(request->url(), itube, sizeof(itube),request);
  else if (request->url() == "/favicon.png") handleStreamFlashFile(request->url(), faviconpng, sizeof(faviconpng),request);
  else if (request->url() == "/rss.json") handleStreamGzipFlashFile(request->url(), rssjson, sizeof(rssjson),request);
  else sendResponse(404,"Not Found",request);
}

String getResultCodeText(int resultCode) {
  switch (resultCode) {
    case UPD_SUCCESS:
      return "SUCCESS";
      break;
    case UPD_NO_CHANGE:
      return "SUCCESS (NO CHANGES)";
      break;
    case UPD_SEC_CHANGE:
      return "SUCCESS (SECONDARY CHANGES)";
      break;
    case UPD_DATA_ERROR:
      return "DATA ERROR";
      break;
    case UPD_UNAUTHORISED:
      return "UNAUTHORISED";
      break;
    case UPD_HTTP_ERROR:
      return "HTTP ERROR";
      break;
    case UPD_INCOMPLETE:
      return "INCOMPLETE DATA RECEIVED";
      break;
    case UPD_NO_RESPONSE:
      return "NO RESPONSE FROM SERVER";
      break;
    case UPD_TIMEOUT:
      return "TIMEOUT WAITING FOR SERVER";
      break;
    default:
      return "OTHER ERROR";
      break;
  }
}

// Forward declaration - defined further down (alongside nextFetchDelay(), which uses it too), needed
// here to report the current paced interval below.
unsigned long computePacedIntervalMs();

// Send some useful system & station information to the browser
void handleInfo(AsyncWebServerRequest *request) {
  unsigned long uptime = millis();
  char sysUptime[30];
  int days = uptime / msDay ;
  int hours = (uptime % msDay) / msHour;
  int minutes = ((uptime % msDay) % msHour) / msMin;

  sprintf(sysUptime,"%d days, %d hrs, %d min", days,hours,minutes);

  String message = "Free Heap: " + String(ESP.getFreeHeap()) + "\nMin Heap: " + String(ESP.getMinFreeHeap()) + "\nLargest free block: " + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)) + "\nHostname: " + String(hostname) + "\nFirmware version: v" + firmwareVersionString() + " " + getBuildTime() + "\nSystem uptime: " + String(sysUptime) + "\nFree LittleFS space: " + String(LittleFS.totalBytes() - LittleFS.usedBytes());
  message+="\nCore Plaform: " + String(ESP.getCoreVersion()) + "\nCPU speed: " + String(ESP.getCpuFreqMHz()) + "MHz\nCPU Temperature: " + String(temperatureRead()) + "\nWiFi network: " + String(WiFi.SSID()) + "\nWiFi signal strength: " + String(WiFi.RSSI()) + "dB";

  sprintf(sysUptime,"%02d:%02d:%02d %02d/%02d/%04d",timeinfo.tm_hour,timeinfo.tm_min,timeinfo.tm_sec,timeinfo.tm_mday,timeinfo.tm_mon+1,timeinfo.tm_year+1900);
  message+="\nSystem clock: " + String(sysUptime);
  if (ghUpdate.releaseId.length()) {
    message+="\nGithub: " + ghUpdate.releaseId;
  }

  if (schedulerActive) message+="\nScheduler active, next event at " + String(nextSlotEventTime);
  else if (carouselActive) message+="\nCarousel active, next event at " + String(nextSlotEventTime);

  message+="\nCurrent location code: " + String(locationCode) + "\nCurrent location name: " + String(locationName) + "\nSuccessful: " + String(dataLoadSuccess) + "\nFailures: " + String(dataLoadFailure) + "\nTime since last data load: " + String((int)((millis()-lastDataLoadTime)/1000)) + " seconds";
  if (dataLoadFailure) message+="\nTime since last failure: " + String((int)((millis()-lastLoadFailure)/1000)) + " seconds";
  {
    // Heap shape, to tell a leak (allocated blocks / bytes keep climbing cycle after cycle) from plain
    // fragmentation (they stay level while the largest free block shrinks).
    multi_heap_info_t hi;
    heap_caps_get_info(&hi, MALLOC_CAP_8BIT);
    message+="\nHeap blocks: allocated " + String(hi.allocated_blocks) + " (" + String(hi.total_allocated_bytes) + " bytes), free " + String(hi.free_blocks);
  }
  if (station.numServices) {
    message+="\nPrimary: " + String(station.service[0].via) + " -> " + String(station.service[0].destination) + " | calling-at " + (station.callingKnown ? "known" : "UNKNOWN") + ": " + String(station.calling);
  }
  if (emptyEventMillis) {
    message+="\nLast empty-board event: " + String((millis()-emptyEventMillis)/1000) + "s ago (loaded " + String(emptyEventLoaded) +
      ", after repeat-drop " + String(emptyEventAfterDrop) + ", fetch worker held " + String(emptyEventWorker) + ")";
  }
  if (apiBudgetPacingEnabled) {
    unsigned long pacedMs = computePacedIntervalMs();
    unsigned long effectiveMs = pacedMs > (unsigned long)apiRefreshRate ? pacedMs : (unsigned long)apiRefreshRate;
    message+="\nAPI usage this month: " + String(apiUsageThisMonth) + " / " + String(apiMonthlyBudget) +
      " (current fetch interval: " + String((int)(effectiveMs/1000)) + "s)";
  }
  if (boardMode == MODE_SE_METRO && trafiklabPtr) message+="\nTrafiklab requests since boot: " + String(trafiklabPtr->getApiRequestCount());
  message+="\nLast Result: ";
  message+=String(jsonKeyBuffer.lastResultMessage);
  message+="\nUpdate result code: ";
  message+=getResultCodeText(lastUpdateResult);
  message+="\nServices: " + String(station.numServices) + "\nMessages: ";
  int nMsgs = messages.numMessages - 1;
  message+=String(nMsgs) + "\n";

  if (rssEnabled) {
    message+="Last RSS result: " + getResultCodeText(lastRssUpdateResult) + "\nNext RSS update: " + String(nextRssUpdate-millis()) + "ms\n\n";
  }

  if (weatherEnabled) {
    message+="Last weather result: " + getResultCodeText(lastWeatherUpdateResult) + "\nNext weather update: " + String(nextWeatherUpdate-millis()) + "ms";
  }
  sendResponse(200,message,request);
}

// Stream the index.htm page unless we're in first time setup and need the api keys
void handleRoot(AsyncWebServerRequest *request) {
  if (!apiKeys) {
    if (LittleFS.exists("/keys.htm")) handleStreamFile("/keys.htm",request); else handleStreamGzipFlashFile("/keys.htm",keyshtm,sizeof(keyshtm),request);
  } else {
    if (LittleFS.exists("/index_d.htm")) handleStreamFile("/index_d.htm",request); else handleStreamGzipFlashFile("/index.htm",indexhtm,sizeof(indexhtm),request);
  }
}

// Send the firmware version to the client (called from index.htm)
void handleFirmwareInfo(AsyncWebServerRequest *request) {
  String response = "{\"firmware\":\"" + firmwareVersionString() + "\"}";
  request->send(200,contentTypeJson,response);
}

// Force a reboot of the ESP32
void handleReboot(AsyncWebServerRequest *request) {
  sendResponse(200,"The Departures Board is restarting...",request);
  restartTimer.once(1, []() { ESP.restart(); });
}

// Erase the stored WiFiManager credentials
void handleEraseWiFi(AsyncWebServerRequest *request) {
  sendResponse(200,"Erasing stored WiFi settings.\n\nYou will need to connect to the \"Departures Board\" network and use WiFi Manager to reconfigure the settings.",request);
  restartTimer.once(1, []() { WiFiManager wm; wm.resetSettings(); ESP.restart();});
}

// "Factory reset" the app - delete WiFi, format file system and reboot
void handleFactoryReset(AsyncWebServerRequest *request) {
  sendResponse(200,"Factory reseting the Departures Board...",request);
  restartTimer.once(1, []() { WiFiManager wm; wm.resetSettings(); LittleFS.format(); ESP.restart();});
}

// Interactively change the brightness of the OLED panel (called from index.htm)
void handleBrightness(AsyncWebServerRequest *request) {
  if (request->hasParam("b")) {
    int level = request->getParam("b")->value().toInt();
    if (level>0 && level<256) {
      u8g2.setContrast(level);   // preview only - the saved day/night levels change when the settings are saved
      sendResponse(200,"OK",request);
      return;
    }
  }
  sendResponse(200,"invalid request",request);
}

// Streams the OLED frame buffer as a 1-bit BMP so the web GUI can show what the board is displaying (/screen.bmp)
void streamScreenBMP(U8G2 &u8g2, AsyncWebServerRequest *request) {
  const uint8_t *buf = u8g2.getBufferPtr();
  if (!buf) {
    request->send(500, "text/plain", "U8g2 buffer unavailable");
    return;
  }

  // Physical buffer dimensions (256x64 for SSD1322)
  const uint16_t width         = u8g2.getBufferTileWidth() * 8;
  const uint16_t height        = u8g2.getBufferTileHeight() * 8;
  const uint32_t rowStride     = ((width + 31) / 32) * 4;
  const uint32_t pixelDataSize = rowStride * height;
  const uint32_t fileSize      = 62 + pixelDataSize;

  // Fixed 62-byte BMP header + 2-colour palette (captured by value for the async callback)
  const std::array<uint8_t, 62> header = {{
    // BITMAPFILEHEADER (14 bytes)
    'B', 'M',
    (uint8_t)(fileSize), (uint8_t)(fileSize >> 8),
    (uint8_t)(fileSize >> 16), (uint8_t)(fileSize >> 24),
    0, 0, 0, 0,
    62, 0, 0, 0,

    // BITMAPINFOHEADER (40 bytes)
    40, 0, 0, 0,
    (uint8_t)(width), (uint8_t)(width >> 8),
    (uint8_t)(width >> 16), (uint8_t)(width >> 24),
    (uint8_t)(height), (uint8_t)(height >> 8),
    (uint8_t)(height >> 16), (uint8_t)(height >> 24),
    1, 0,
    1, 0,
    0, 0, 0, 0,
    (uint8_t)(pixelDataSize), (uint8_t)(pixelDataSize >> 8),
    (uint8_t)(pixelDataSize >> 16), (uint8_t)(pixelDataSize >> 24),
    0, 0, 0, 0,
    0, 0, 0, 0,
    2, 0, 0, 0,
    2, 0, 0, 0,
    // Colour table (8 bytes, BGRA)
    0x00, 0x00, 0x00, 0x00, // Index 0: black (pixel off)
    0xFF, 0xFF, 0xFF, 0x00  // Index 1: white (pixel on)
  }};

  AsyncWebServerResponse *response = request->beginResponse(
    "image/bmp",
    fileSize,
    [buf, width, height, rowStride, fileSize, header](uint8_t *buffer, size_t maxLen, size_t index) -> size_t {
      if (index >= fileSize) return 0;

      const size_t bytesToWrite = (maxLen < (fileSize - index)) ? maxLen : (fileSize - index);

      for (size_t i = 0; i < bytesToWrite; i++) {
        const size_t pos = index + i;

        if (pos < header.size()) {
          buffer[i] = header[pos];
        } else {
          const size_t   dataOffset = pos - header.size();
          const uint16_t bmpRow     = dataOffset / rowStride;
          const uint16_t rowByte    = dataOffset % rowStride;
          const uint16_t y          = (height - 1) - bmpRow; // BMP stores rows bottom-to-top
          const uint16_t xStart     = rowByte * 8;

          uint8_t outByte = 0;
          if (xStart < width) {
            const uint32_t pageOffset = (y >> 3) * width;
            const uint8_t  u8g2Mask   = 1 << (y & 7);
            const uint8_t  bits       = ((width - xStart) < 8) ? (width - xStart) : 8;

            for (uint8_t bit = 0; bit < bits; bit++) {
              if (buf[pageOffset + xStart + bit] & u8g2Mask) {
                outByte |= (0x80 >> bit);
              }
            }
          }
          buffer[i] = outByte;
        }
      }

      return bytesToWrite;
    }
  );
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

// Web GUI has requested updates be installed
void handleOtaUpdate(AsyncWebServerRequest *request) {
  sendResponse(200,"Update initiated - check the Departure Board display for progress.",request);
  manualUpdateCheck = true;
}

void doManualOtaCheck() {
  u8g2.clearBuffer();
  u8g2.setFont(NatRailTall12);
  centreText("Henter seneste firmware-info fra GitHub...",26);
  u8g2.sendBuffer();

  if (ghUpdate.getLatestRelease()==UPD_SUCCESS) {
    checkForFirmwareUpdate();
  } else {
    for (int i=15;i>=0;i--) {
      showUpdateCompleteScreen("Tjek for firmwareopdatering mislykkedes","Kunne ikke hente information om seneste udgivelse.",jsonKeyBuffer.lastResultMessage,"",i,false);
      delay(1000);
    }
  }
  // Always restart
  ESP.restart();
}

// Endpoint for controlling sleep mode
void handleControl(AsyncWebServerRequest *request) {
  String resp = "{\"sleeping\":";
  if (request->hasParam("sleep")) {
    if (request->getParam("sleep")->value() == "1") forcedSleep=true; else forcedSleep=false;
    forcedSleepByTap = false;
  }
  if (request->hasParam("clock")) {
    if (request->getParam("clock")->value() == "1") sleepClock=true; else sleepClock=false;
  }
  resp += (isSleeping || forcedSleep) ? "true":"false";
  resp += ",\"display\":";
  resp += (sleepClock || (!isSleeping && !forcedSleep)) ? "true":"false";
  resp += "}";
  request->send(200, contentTypeJson, resp);
}

/*
 * External data functions - weather, stationpicker, firmware updates
 */

// Call the National Rail Station Picker (called from index.htm)
void handleStationPicker(AsyncWebServerRequest *request)
{
  if (!request->hasParam("q")) {
    sendResponse(400,"Missing Query",request);
    return;
  }

  String query = request->getParam("q")->value();
  if (query.length() <= 2) {
    sendResponse(400,"Query too short",request);
    return;
  }

  const char* host = "stationpicker.nationalrail.co.uk";
  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(4000);

  if (!client.connect(host, 443)) {
    sendResponse(408, "NR Connect Timeout",request);
    return;
  }

  client.print(String("GET /stationPicker/") + query + " HTTP/1.0\r\n"
               "Host: stationpicker.nationalrail.co.uk\r\n"
               "Referer: https://www.nationalrail.co.uk\r\n"
               "Origin: https://www.nationalrail.co.uk\r\n"
               "Connection: close\r\n\r\n");

  int requestTimer = 0;
  while (!client.available() && requestTimer<1000) {
    requestTimer++;
    delay(1);
  }

  if (!client.available()) {
    client.stop();
    sendResponse(408,"NRQ Timeout",request);
  }

  String statusLine = client.readStringUntil('\n');

  if (statusLine.indexOf("200") == -1) {
    client.stop();
    sendResponse(503, statusLine, request);
    return;
  }

  // Skip the remaining headers
  while (client.connected() || client.available()) {
    String line = client.readStringUntil('\n');
    if (line == "\r") break;
  }

  // Start sending response
  AsyncResponseStream *response = request->beginResponseStream("application/json");
  uint8_t buffer[512];
  unsigned long timeout = millis() + 5000UL;
  while ((client.connected() || client.available()) && millis() < timeout) {
    int len = client.read(buffer, sizeof(buffer));
    if (len > 0) {
      response->write(buffer, len);
      delay(1);
    }
  }

  client.stop();
  request->send(response);
}

// Call Rejseplanen's own stop-name search (called from index.htm's DK Tog/Letbane/DK Bus/S-tog
// name-search typeaheads) - unlike handleStationPicker() above, this doesn't pass the upstream
// response straight through: a location.name response embeds every matching stop's full product
// list (IC/Re/S-tog lines etc., several KB per match), so rejseplanenClient::searchStops() parses
// it server-side and returns just the compact name+id pairs the typeahead actually needs.
void handleDkStationPicker(AsyncWebServerRequest *request) {
  if (!request->hasParam("q")) {
    sendResponse(400,"Missing Query",request);
    return;
  }
  String query = request->getParam("q")->value();
  if (query.length() <= 1) {
    sendResponse(400,"Query too short",request);
    return;
  }
  if (!rejseplanenKey[0]) {
    sendResponse(400,"No Rejseplanen API key configured",request);
    return;
  }
  String result = rejseplanenData.searchStops(query.c_str(), rejseplanenKey, 8);
  request->send(200,"application/json",result);
}

// Same idea for the Swedish boards: Trafiklab's stop-name search, narrowed to stops with tunnelbana.
void handleSeStationPicker(AsyncWebServerRequest *request) {
  if (!request->hasParam("q")) {
    sendResponse(400,"Missing Query",request);
    return;
  }
  String query = request->getParam("q")->value();
  if (query.length() <= 1) {
    sendResponse(400,"Query too short",request);
    return;
  }
  if (!trafiklabKey[0]) {
    sendResponse(400,"No Trafiklab API key configured",request);
    return;
  }
  trafiklabClient *c = tl();
  String result = c ? c->searchStops(query.c_str(), trafiklabKey, "METRO", 8) : String("[]");
  request->send(200,"application/json",result);
}

/*
 * Setup / Loop functions
*/

// Asks for a fetch NOW rather than at the next scheduled time - used when the board has a reason not to
// wait (the first departure has gone but the data is stale; the list ran dry; calling-at is unknown).
// These bypass the refresh interval and so the monthly budget pacer, which is exactly why they must be
// bounded: an unbounded version of this (asked for again on every pass of the main loop while a train
// stayed overdue and "stale") sent ~150 requests per departed train - 22,000 in a day on the S-tog
// board - see departureBoardLoop()'s departed-train check. So: at most one per 45 seconds, never while
// a fetch is already running, and none at all once 95% of the month's budget is spent.
static unsigned long lastEarlyFetchMillis = 0;
static void requestEarlyFetch() {
  if (fetchInProgress) return;
  if (lastEarlyFetchMillis && millis() - lastEarlyFetchMillis < 45000UL) return;
  if (apiBudgetPacingEnabled && apiMonthlyBudget && (unsigned long)apiUsageThisMonth * 100UL >= (unsigned long)apiMonthlyBudget * 95UL) return;
  lastEarlyFetchMillis = millis();
  nextDataUpdate = millis();
}

//
// The main processing cycle for the National Rail Departures Board
//
void departureBoardLoop() {

  if (millis() > nextDataUpdate && !fetchInProgress && !fetchComplete && !isSleeping && wifiConnected) {
    if (!firstLoad) showUpdateIcon(true);
    // Initiate a background update on Core 0
    fetchMode = FETCH_BOARD;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
    if (firstLoad) {
      waitForFirstLoad();
      if (lastUpdateResult == UPD_NO_CHANGE || lastUpdateResult == UPD_SEC_CHANGE) lastUpdateResult = UPD_SUCCESS;
    }
  }

  if (fetchComplete && updateIconVisible) showUpdateIcon(false);

  if (fetchComplete && lastUpdateResult == UPD_SEC_CHANGE && !isScrollingService && !isSleeping && !trainDepartedAnimating) {
    fetchComplete = false;
    updateRailDepartures();
    if (station.numServices) {
      if (!station.service[0].via[0]) isShowingVia=false;
      drawPrimaryService(isShowingVia);
      u8g2.updateDisplayArea(0,1,32,3);
      if (station.calling[0] && showFullCalling) {
        for (int i=0;i<numMessages;i++) {
          if (isCallingMessage(line2[i])) {
            // refresh the calling at times
            sprintf(line2[i],isSwedishBoard()?"Stannar vid: %s":"Stopper ved: %s",station.calling);
            break;
          }
        }
      }
    }
    if (noScrolling && station.numServices>1) {
      drawServiceLine(1,LINE2);
    }
  }

  // Never apply a finished result while another fetch is running: the fetch worker (Core 0) starts every
  // fetch by emptying its shared result buffer (rejseplanenClient's xStation) and then fills it in as it
  // parses, and applying a result copies straight out of that buffer. A result that was finished but
  // deferred for a moment (a calling-at line mid-scroll, the departed-train animation, ...) could be
  // applied just after the NEXT fetch had begun - copying an empty or half-built list, and showing
  // "Der er ingen planlagte afgange" until that fetch finished and the board redrew itself. Waiting for
  // the running fetch to finish applies the fresher result instead, and the stale one is simply skipped.
  if (fetchComplete && !fetchInProgress && lastUpdateResult != UPD_SEC_CHANGE && !isScrollingService && !isSleeping && !trainDepartedAnimating) {
    if (!isScrollingStops || (!showFullCalling && isShowingCalling) || (!showFullMsgs && !isShowingCalling)) {
      fetchComplete = false;
      // Get the update data if there is any
      if (lastUpdateResult == UPD_SUCCESS) {
        // Retrieve the updated data
        updateRailDepartures();
        drawStationBoard();
        if (!station.numServices) {
          emptyEventMillis = millis() ? millis() : 1;
          emptyEventAfterDrop = station.numServices;
          emptyEventWorker = xfrStation.numServices;
        }
      } else if (lastUpdateResult == UPD_NO_CHANGE) {
        lastDataLoadTime = millis();
        noDataLoaded = false; noDataFailureStreak = 0;
        dataLoadSuccess++;
      } else if (lastUpdateResult == UPD_DATA_ERROR || lastUpdateResult == UPD_TIMEOUT || lastUpdateResult == UPD_HTTP_ERROR) {
        lastLoadFailure=millis();
        dataLoadFailure++;
        // The first fetch after a board reset (waking from sleep, a tap, saving settings, a scheduler switch)
        // failing once or twice is routine on a weak WiFi link and recovers within seconds - the screen
        // already showing is the startup/progress screen, which is the honest thing to leave up. The
        // "no data for this stop-id, check your config" screen is for when it's really not working.
        if (noDataLoaded && ++noDataFailureStreak >= 4) showNoDataScreen();
      } else if (lastUpdateResult == UPD_UNAUTHORISED) {
        showTokenErrorScreen();   // and carry on - see showTokenErrorScreen()/nextFetchDelay() for why this must not hang
      } else {
        dataLoadFailure++;
      }
    }
  }

  if (millis()>timer && numMessages && !isScrollingStops && !isSleeping && !trainDepartedAnimating && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR && !noScrolling && !noDataLoaded) {
    // Need to start a new scrolling messages line
    prevMessage = currentMessage;
    prevScrollStopsLength = scrollStopsLength;
    currentMessage++;
    if (currentMessage>=numMessages) currentMessage=0;
    scrollStopsXpos=msgMargin;
    scrollStopsYpos=10;
    scrollStopsLength = getMixedStringWidth(line2[currentMessage],u8g2_font_6x10_tf);
    isScrollingStops=true;
    if (isCallingMessage(line2[currentMessage])) isShowingCalling=true; else isShowingCalling=false;
  }

  // Check if there's a via destination
  if (millis()>viaTimer) {
    if (station.numServices && station.service[0].via[0] && !isSleeping && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR && !trainDepartedAnimating) {
      isShowingVia = !isShowingVia;
      drawPrimaryService(isShowingVia);
      u8g2.updateDisplayArea(0,1,32,3);
      if (isShowingVia) viaTimer = millis()+3000; else viaTimer = millis()+4000;
    }
  }

  if (millis()>serviceTimer && !isScrollingService && !isSleeping && !noServiceClockIsActive && !noDataLoaded && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
    // Need to change to the next service if there is one
    if ((station.numServices <= 1 || (station.numServices==2 && noScrolling)) && !weatherMsg[0]) {
      // There's no other services and no weather so just so static attribution.
      drawServiceLine(1+((station.numServices==2 && noScrolling)?1:0),LINE3);
      serviceTimer = millis() + 30000;
      isScrollingService = false;
    } else {
      prevService = line3Service;
      line3Service++;
      if (station.numServices) {
        // How many "extra" info slots exist beyond the departure list itself: weather (if enabled)
        // and the mandatory attribution (not shown on DK Rail - see drawServiceLine). The extra
        // slots occupy indices numServices .. numServices+extraSlots-1, so wrap as soon as
        // line3Service would reach numServices+extraSlots (>=, not >, which let one dead slot
        // through regardless of extraSlots - the actual cause of the still-visible gap).
        int extraSlots = (weatherMsg[0]?1:0) + ((boardMode!=MODE_DKRAIL && boardMode!=MODE_STOG && boardMode!=MODE_METRO)?1:0);
        if (line3Service>=station.numServices+extraSlots) line3Service=(noScrolling && station.numServices>1) ? 2:1;  // First 'other' service
      } else {
        if (weatherMsg[0] && line3Service>1) line3Service=0;
      }
      scrollServiceYpos=10;
      isScrollingService = true;
    }
  }

  if (isScrollingStops && millis()>timer && !isSleeping && !noScrolling && !trainDepartedAnimating) {
    // Widened 1px on top vs. the base font's own 9px row height, as safety margin: u8g2_font_6x10_tf
    // is a 10px font, and drawMixedStr()'s per-glyph vertical correction (see its own comment) can
    // still place a tall accent glyph a pixel above where the base font's own glyphs ever reach. The
    // bottom edge is left alone: for the common case (msgLine == LINE4) it already sits exactly at
    // the screen's bottom row.
    blankArea(msgMargin,msgLine-1,msgWidth,10);
    u8g2.setClipWindow(msgMargin,msgLine-1,SCREEN_WIDTH,msgLine+9);
    if (scrollStopsYpos) {
      // we're scrolling up the message initially
      // if the previous message didn't scroll then we need to scroll it up off the screen
      if (prevScrollStopsLength && prevScrollStopsLength<msgWidth) {
        if (!isCallingMessage(line2[prevMessage])) centreMixedText(line2[prevMessage],scrollStopsYpos+msgLine-12,u8g2_font_6x10_tf,msgMargin,msgWidth);
        else drawMixedStr(msgMargin,scrollStopsYpos+msgLine-12,line2[prevMessage],u8g2_font_6x10_tf); // Handle very short calling at lists
      }
      if (scrollStopsLength<msgWidth && !isCallingMessage(line2[currentMessage])) centreMixedText(line2[currentMessage],scrollStopsYpos+msgLine-2,u8g2_font_6x10_tf,msgMargin,msgWidth); // Centre text if it fits
      else drawMixedStr(msgMargin,scrollStopsYpos+msgLine-2,line2[currentMessage],u8g2_font_6x10_tf);
      scrollStopsYpos--;
      if (scrollStopsYpos==0) timer=millis()+1500;
    } else {
      // we're scrolling left
      if (scrollStopsLength<msgWidth && !isCallingMessage(line2[currentMessage])) centreMixedText(line2[currentMessage],msgLine-1,u8g2_font_6x10_tf,msgMargin,msgWidth); // Centre text if it fits
      else drawMixedStr(scrollStopsXpos,msgLine-1,line2[currentMessage],u8g2_font_6x10_tf);
      if (scrollStopsLength < msgWidth) {
        // we don't need to scroll this message, it fits so just set a longer timer
        timer=millis()+6000;
        isScrollingStops=false;
      } else {
        // The København H S-tog "Stopper ved" list can run to a dozen-plus stops even with the
        // times dropped (see the omitCallingTimes comment in rejseplanenClient.cpp) - scroll it
        // noticeably faster than every other message so it doesn't dominate the display for ages.
        // Metro's lists are just as long (M1 to Vestamager is 20+ stops), so same speed there.
        scrollStopsXpos -= (isCallingMessage(line2[currentMessage]) && (useSTogStyle(0) || useMetroStyle(0))) ? 2 : 1;
        if (scrollStopsXpos < -scrollStopsLength+msgMargin) {
          isScrollingStops=false;
          timer=millis()+500;  // pause before next message
        }
      }
    }
    u8g2.setMaxClipWindow();
    // Push this row's own redraw explicitly, scoped to exactly the rows it just touched
    // (msgLine-1 to msgLine+9, matching the clip window above), rather than relying on some
    // OTHER row's own updateDisplayArea call to incidentally cover it. LINE1's own push
    // (u8g2.updateDisplayArea(0,1,32,3), see the ping-pong scroll block below) only reaches
    // down to pixel row 32 - for the default msgLine==LINE2 (28), this row runs to row 37, so
    // that push was only ever flushing this row's TOP ~5px, never its bottom ~5px. When LINE1
    // was ALSO actively scrolling (pushing that partial rectangle on its own fast ~25ms cadence)
    // at the same time as this row, the two ended up flushed to the panel out of step with each
    // other - the top slice of this text one tick ahead/behind the bottom slice - which shows up
    // as a horizontal shear ("cursive"-looking) distortion. Rounding out to whole 8px tiles (u8x8
    // addresses rows in 8px bands - see u8x8_d_ssd1322.c's DRAW_TILE handler) so partial tiles are
    // never left half-flushed.
    int msgTileY = (msgLine-1)/8;
    int msgTileH = (msgLine+16)/8 - msgTileY; // ceil((msgLine+9)/8) - msgTileY
    u8g2.updateDisplayArea(0,msgTileY,32,msgTileH);
  }

  if (isScrollingService && millis()>serviceTimer && !isSleeping && !noServiceClockIsActive) {
    // Widened 1px top and bottom vs. the base font's own 9px row height - see the matching comment
    // above the calling-at message block for why (safety margin around drawMixedStr()'s per-glyph
    // vertical correction). This row has clearance on both sides (LINE2's content ends well above
    // LINE3, and LINE4 starts well below LINE3+9), so unlike the calling-at row this one can safely
    // widen on both edges.
    blankArea(0,LINE3-1,256,11);
    if (scrollServiceYpos) {
      // we're scrolling the service into view. suppressDestScrolling makes drawServiceLine()'s own
      // destination drawing fall back to plain truncation for these two calls, so it never touches
      // u8g2's clip window itself - this outer window is the only one active during the transition.
      u8g2.setClipWindow(0,LINE3-1,256,LINE3+10);
      suppressDestScrolling = true;
      // if the prev service is showing, we need to scroll it up off
      if (prevService>0) drawServiceLine(prevService,scrollServiceYpos+LINE3-12);
      drawServiceLine(line3Service,scrollServiceYpos+LINE3-1);
      suppressDestScrolling = false;
      u8g2.setMaxClipWindow();
      scrollServiceYpos--;
      if (scrollServiceYpos==0) {
        serviceTimer=millis()+5000;
        isScrollingService=false;
      }
    }
  }

  // Ping-pong scroll any destination that doesn't fit its column (see drawScrollingDestination()).
  // Each row's own state.active/state.nextStep (set the last time that row was drawn) gates this,
  // so it's a no-op unless something actually needs animating and is due for its next step - and it
  // deliberately skips LINE3 while isScrollingService's own scroll-in transition is still playing,
  // picking up only once that settles into its static "resting" display.
  if (!isSleeping && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
    destScrollState &activePrimaryScroll = isShowingVia ? primaryViaScroll : primaryDestScroll;
    if (!trainDepartedAnimating && activePrimaryScroll.active && millis()>=activePrimaryScroll.nextStep) {
      drawPrimaryService(isShowingVia);
      u8g2.updateDisplayArea(0,1,32,3);
    }
    if (line2DestScroll.active && millis()>=line2DestScroll.nextStep && noScrolling && station.numServices>1) {
      drawServiceLine(1,LINE2);
    }
    if (line3DestScroll.active && millis()>=line3DestScroll.nextStep && !isScrollingService) {
      drawServiceLine(line3Service,LINE3);
    }
  }

  // "Train departed" animation trigger: there's no "has departed" field in this data (checked the
  // actual API schema), so this is inferred the same way everything else here that needs a "how
  // long until/since" figure does - comparing the departure's own time (realtime if present, else
  // scheduled) against the board's clock, same pattern as the Letbane countdown in
  // drawUndergroundService(). Waits a full minute past the departure time (not the instant it
  // passes) before triggering, giving the next real data fetch a bit of a head start - reduces (but
  // doesn't guarantee, see promoteNextService() below) the odds it hasn't caught up yet by the time
  // the animation ends. Only triggers once per departure (trainDepartedFingerprint), not every
  // frame while a passed time lingers in service[0] waiting for the next fetch to drop it. Also
  // applies to cancelled services now - they used to be excluded here, which meant a cancelled
  // service just sat at the top of the board indefinitely instead of clearing at its departure time
  // like every other service. effTime already falls back to sTime for a cancelled service (its etd
  // is the non-numeric "Aflyst", not a real time), so the same comparison works unchanged.
  if (!trainDepartedAnimating && !isSleeping && station.numServices && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
    const char *effTime = isDigit(station.service[0].etd[0]) ? station.service[0].etd : station.service[0].sTime;
    int h=0,m=0;
    sscanf(effTime,"%d:%d",&h,&m);
    long deltaSec = (long)(h*3600+m*60+(useMetroStyle(0)?station.service[0].sSec:0)) - (long)(timeinfo.tm_hour*3600+timeinfo.tm_min*60+timeinfo.tm_sec);
    if (deltaSec < -3600) deltaSec += 86400; // midnight rollover - actually tomorrow's early departure, not overdue
    char fingerprint[320];
    snprintf(fingerprint,sizeof(fingerprint),"%s|%s|%s",station.service[0].sTime,station.service[0].destination,station.service[0].serviceID);
    // S-tog runs frequently enough during busy periods that leaving a departed service up for the
    // usual full minute makes the board feel stale - clear it after 15 seconds there instead.
    long departedThresholdSec = (useSTogStyle(0) || useMetroStyle(0)) ? -15 : -60;
    // A service creeping past the threshold doesn't necessarily mean it's actually departed - a
    // delay that grows a minute at a time (common) means the LAST fetch's rtTime estimate can go
    // stale before the next one lands, and the board's clock catching up to that stale estimate
    // looks identical to a genuine departure. Only trust the threshold crossing when the data behind
    // it is reasonably fresh; if it's been a while since the last successful load, force one now and
    // wait for it rather than animating away a train whose delay may have simply grown further in
    // the meantime - re-evaluated fresh next time this runs, once that fetch lands.
    // ...but not forever: if fetches keep failing (a network outage, or - as seen - this board's own
    // memory too fragmented to open a connection at all), "wait for fresh data first" meant the board
    // sat on the same overdue first departure for as long as the outage lasted, even with a whole list
    // of later departures stored. Once a train is two minutes beyond the threshold with no fresh data to
    // contradict it, it has gone - a delay that long and unconfirmed is far less likely than a stuck
    // fetch - so step past it and keep working through the list; the next successful fetch replaces
    // the whole list with the truth anyway.
    // "Fresh" is judged from when the last good fetch FINISHED, not when the display got round to applying
    // it (lastDataLoadTime): a result can sit waiting for a calling-at line to finish scrolling, and
    // judging by the apply time called perfectly fresh data stale, which forced yet another fetch.
    bool dataFreshEnoughToTrust = (millis() - lastDataLoadTime) <= 20000UL || (millis() - lastFetchOkMillis) <= 20000UL || deltaSec <= departedThresholdSec - 120;
    if (deltaSec <= departedThresholdSec && !dataFreshEnoughToTrust) {
      if (millis() < nextDataUpdate && !fetchComplete) requestEarlyFetch();
    } else if (deltaSec <= departedThresholdSec && strcmp(trainDepartedFingerprint,fingerprint)!=0) {
      strlcpy(trainDepartedFingerprint,fingerprint,sizeof(trainDepartedFingerprint));
      trainDepartedAnimating = true;
      trainDepartedXpos = 0;
      trainDepartedMoveTime = millis() + 1500; // rest in place for 1.5s before sliding off
      // Discard any fetch that's already sitting completed-but-unconsumed at this point (the block
      // that would normally apply it is gated on !trainDepartedAnimating, so it's been waiting) -
      // it was taken before this departure was recognised as departed, so it can still list the
      // very service we're about to animate away and promote past. Left alone, that stale result
      // gets applied the instant the animation ends, silently reverting the correct promotion back
      // to the departed service until the next real fetch (see nextDataUpdate below) lands - which
      // is exactly the "old departure hangs around for a second or two" symptom this fixes.
      fetchComplete = false;
      // Clear the calling-at/message scroll line immediately rather than leaving it showing the
      // just-departed service's stops until the next real data fetch rebuilds it (which could be
      // tens of seconds away) - it was also still actively scrolling behind the departed-train
      // animation until the two blocks above this one were gated on !trainDepartedAnimating.
      numMessages = 0;
      currentMessage = 0;
      isScrollingStops = false;
      isShowingCalling = false;
      blankArea(msgMargin,msgLine-1,msgWidth,10);
    }
  }

  if (trainDepartedAnimating) {
    // Same widened bounds as drawPrimaryService()'s own blankArea(), so nothing this icon draws can
    // linger uncleared for the same reason Ø once did there.
    blankArea(0,LINE1-2,256,LINE2-LINE1+2);
    drawTrainIcon(trainDepartedXpos,LINE1+3);
    u8g2.updateDisplayArea(0,1,32,3);
    // Sits still (redrawn but not moved) until trainDepartedMoveTime, then slides right at ~120px/
    // sec - half the previous speed - taking about 2 more seconds to clear the screen.
    if (millis() >= trainDepartedMoveTime) trainDepartedXpos += 3;
    if (trainDepartedXpos > SCREEN_WIDTH) {
      trainDepartedAnimating = false;
      // A real data refresh may not have landed by now, in which case service[0] is still the very
      // departure that just animated away - drawing it again would look like the animation did
      // nothing. Locally shift the list down one slot instead of waiting on the network, same as
      // Rejseplanen/National Rail will themselves do on the next real fetch.
      promoteNextService();
      // For S-tog, the newly-promoted primary's calling-at is usually already sitting in
      // rejseplanenClient's persistent line+direction cache (see fetchDepartures()'s
      // useLineDirCache) from an earlier departure on the same line+direction - a pure local
      // lookup, no fetch involved, so this can show correct calling-at the INSTANT the promotion
      // happens. Checked first, before the older pre-fetch consumption below, since it doesn't
      // depend on timing (pre-fetch only helps if it happened to land before THIS promotion; the
      // cache helps as soon as this line+direction has EVER been seen, on any earlier departure).
      if (lookupLineDirCalling()) {
        station.callingKnown = true;
        // S-tog services never split (fixed suburban lines) - the cache only
        // ever holds calling/origin, never splitInfo, so explicitly clear it here rather than risk
        // it lingering from whatever the previous primary (a genuinely different service) had.
        station.splitInfo[0] = '\0';
      // Whatever's now primary was sitting in position [1] a moment ago, and rejseplanenClient
      // pre-fetches calling-at for that position ahead of time precisely for this moment (see
      // rdStation::nextCalling and fetchDepartures()) - if it landed in time, use it immediately
      // instead of clearing and waiting on a fresh fetch. nextCalling/nextOrigin describe whatever
      // WAS in position [1] either way, so they get consumed (or discarded, if not known) and reset
      // here regardless - position [1] now holds something different that hasn't been pre-fetched yet.
      } else if (station.nextCallingKnown) {
        strlcpy(station.calling, station.nextCalling, sizeof(station.calling));
        strlcpy(station.origin, station.nextOrigin, sizeof(station.origin));
        strlcpy(station.splitInfo, station.nextSplitInfo, sizeof(station.splitInfo));
        station.callingKnown = true;
      } else {
        station.calling[0] = '\0';
        station.origin[0] = '\0';
        station.splitInfo[0] = '\0';
        station.callingKnown = false;
      }
      station.nextCalling[0] = '\0';
      station.nextOrigin[0] = '\0';
      station.nextSplitInfo[0] = '\0';
      station.nextCallingKnown = false;
      // If whatever's now primary ALSO already passed its own departed-threshold, it left too close
      // behind the one that just animated away to be worth a separate animation of its own - S-tog
      // in particular can run services only moments apart during busy periods. Keep silently
      // promoting past any more of these back-to-back departures (recording each one's fingerprint
      // so none of them can trigger their own animation later either) until landing on one that's
      // still genuinely upcoming, or running out of services - only the first departure in a cluster
      // like this gets an animation, the rest just quietly drop off the list along with it.
      while (station.numServices) {
        const char *effTime2 = isDigit(station.service[0].etd[0]) ? station.service[0].etd : station.service[0].sTime;
        int h2=0,m2=0;
        sscanf(effTime2,"%d:%d",&h2,&m2);
        long deltaSec2 = (long)(h2*3600+m2*60+(useMetroStyle(0)?station.service[0].sSec:0)) - (long)(timeinfo.tm_hour*3600+timeinfo.tm_min*60+timeinfo.tm_sec);
        if (deltaSec2 < -3600) deltaSec2 += 86400;
        long departedThresholdSec2 = (useSTogStyle(0) || useMetroStyle(0)) ? -15 : -60;
        if (deltaSec2 > departedThresholdSec2) break; // still upcoming - this is the new primary
        char fingerprint2[320];
        snprintf(fingerprint2,sizeof(fingerprint2),"%s|%s|%s",station.service[0].sTime,station.service[0].destination,station.service[0].serviceID);
        strlcpy(trainDepartedFingerprint,fingerprint2,sizeof(trainDepartedFingerprint));
        promoteNextService();
        // Whatever calling-at was just consumed/discarded above described the service this loop just
        // skipped past, not whichever one it lands on next - invalidate it each time round so a
        // multi-departure cluster can never show a skipped train's stale stops. For S-tog, try
        // the line+direction cache first (same reasoning as the single-promotion case above) before
        // falling back to blank - a back-to-back cluster is exactly the case with no pre-fetch
        // coverage at all beyond position [1], so the cache matters most right here.
        if (lookupLineDirCalling()) {
          station.callingKnown = true;
          station.splitInfo[0] = '\0';  // S-tog never splits - see the single-promotion case above
        } else {
          station.calling[0] = '\0';
          station.origin[0] = '\0';
          station.splitInfo[0] = '\0';
          station.callingKnown = false;
        }
      }
      restoreStopsFromBoardBuffer();
      if (station.numServices) {
        if (!station.service[0].via[0]) isShowingVia = false;
        drawPrimaryService(isShowingVia);
        u8g2.updateDisplayArea(0,1,32,3);
        // Rebuild the message set (see buildServiceMessages()'s own comment for why this promotion
        // path needs to do this explicitly rather than relying on the next drawStationBoard() call -
        // this is the fix for calling-at never appearing after the cache made callingKnown true
        // immediately, skipping the reactive-refetch that used to eventually trigger a rebuild).
        numMessages = 0;
        buildServiceMessages();
        currentMessage = numMessages-1;
        isScrollingStops = false;
      } else {
        // The locally-held list ran out before a fresh fetch landed (a fetch failed or is still in
        // flight). Leaving the cleared row blank looked exactly like "no data" - say what's actually
        // happening instead. The next successful drawStationBoard() clears this away again.
        setTallFont();
        if (isSwedishBoard()) centreMixedText("Uppdaterar avg\xE5ngar...",LINE1-1,u8g2_font_6x13_tf);
        else centreText("Opdaterer afgange...",LINE1-1);
        setSmallFont();
        u8g2.updateDisplayArea(0,1,32,3);
      }
      // The "next departures" row(s) below the primary aren't tied to this animation at all - they're
      // driven by their own independent timer (serviceTimer/line3Service), so without this, whatever
      // they were already showing just sits there untouched (now describing the wrong entry, since
      // the array above just shifted) until that timer happens to come round on its own - which is
      // exactly the "still shows the departed service for a second" gap this is fixing. Force the
      // static LINE2 preview to redraw immediately, and nudge serviceTimer so the existing LINE3
      // rotation logic (a few lines below, in this same loop) picks up the new state on the very next
      // iteration instead of waiting out whatever was left of its normal multi-second interval.
      if (noScrolling && station.numServices>1) drawServiceLine(1,LINE2);
      if (!isScrollingService) serviceTimer = millis();
      // If the pre-fetch above didn't land in time, the promoted service's calling-at list still
      // doesn't exist locally - rather than leaving that to the next regularly scheduled refresh (up
      // to apiRefreshRate away), force one now so the gap is just however long the fetch itself
      // takes. But if the pre-fetch DID land, there's no urgency - letting the natural schedule
      // apply here (instead of an urgent fetch immediately after every single departure) means fewer
      // fetch attempts get bunched up right after the display was just busy animating, which was the
      // most likely reason S-tog - departing far more often than Tog - saw fetches fail more often.
      // Never for Metro: a departure whose line+direction isn't in the lookup table (or whose trip
      // lookup keeps failing) leaves callingKnown false indefinitely, and this would then fire a full
      // API request after EVERY departure - Metro runs every few minutes, so that would burn quota
      // fast. Metro just waits for its normal schedule instead.
      // An EMPTY list is the exception to the Metro rule above: the board has nothing to show at all
      // until a fetch lands, and Metro in particular only ever publishes about four minutes of
      // upcoming departures, so one missed fetch is enough to get here. Bounded - a refetch that
      // fails goes through nextFetchDelay()'s capped fast-retry like any other empty-board failure.
      if ((!station.callingKnown && !isMetroBoard()) || !station.numServices) requestEarlyFetch();
      // Also discard whatever's completed (or still in flight and about to complete) from before -
      // the trigger-time discard above only catches a fetch that was ALREADY sitting done-but-
      // unconsumed when the animation started; one that was still in flight at that point can finish
      // at any point during the ~3.5s animation and would otherwise get applied right here, the
      // instant trainDepartedAnimating goes false - and since it was requested before this departure
      // was recognised, it can still list the very service just promoted past, silently reverting
      // this correct promotion back to the departed one until nextDataUpdate's fresh fetch lands.
      fetchComplete = false;
    }
  }

  if (!isSleeping) {
    // Check if the clock should be updated
    if (!firstLoad) drawCurrentTime();

    // To ensure a consistent refresh rate (for smooth text scrolling), we update the screen every 25ms (around 40fps)
    // so we need to wait any additional ms not used by processing so far before sending the frame to the display controller
    delayMs = frameTimeRail - (millis()-refreshTimer);
    if (delayMs>0) delay(delayMs);
    if (!noServiceClockIsActive) u8g2.updateDisplayArea(0,3,32,4); else u8g2.updateDisplayArea(0,6,32,2);
    refreshTimer=millis();
  }
}

//
// Processing loop for London Underground Arrivals board
//
void undergroundArrivalsLoop() {
  bool fullRefresh = false;

  if (millis()>nextDataUpdate && !fetchInProgress && !fetchComplete && !isSleeping && wifiConnected) {
    if (!firstLoad) showUpdateIcon(true);
    // Initiate a background update on Core 0
    fetchMode = FETCH_BOARD;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
    if (firstLoad) waitForFirstLoad();
    if (lastUpdateResult == UPD_NO_CHANGE) lastUpdateResult = UPD_SUCCESS;
  }

  if (fetchComplete && updateIconVisible) showUpdateIcon(false);

  if (fetchComplete && lastUpdateResult == UPD_NO_CHANGE && !isScrollingPrimary && !isSleeping) {
    fetchComplete = false;
    updateArrivals();
    // Draw the primary service line(s)
    if (station.numServices) {
      drawUndergroundService(0,ULINE1,(showTubeCurrentLocation && isShowingVia && station.origin[0]));
      if (station.numServices>1) drawUndergroundService(1,ULINE2);
    } else {
      setTubeFont();
      blankArea(0,ULINE1,256,ULINE3-ULINE1);
      centreText("Der er ingen planlagte afgange fra denne station.",ULINE1-1+LETBANE_DY);
    }
    fullRefresh = true;
  }

  if (fetchComplete && !fetchInProgress && lastUpdateResult != UPD_NO_CHANGE && (!isScrollingService || !showFullMsgs) && !isScrollingPrimary && !isSleeping) {   // !fetchInProgress: see departureBoardLoop()
    fetchComplete = false;
    isScrollingService = false;
    // Get the updated data
    if (lastUpdateResult == UPD_SUCCESS) {
      updateArrivals();
      drawUndergroundBoard();
    } else if (lastUpdateResult == UPD_DATA_ERROR || lastUpdateResult == UPD_TIMEOUT || lastUpdateResult == UPD_HTTP_ERROR) {
      lastLoadFailure = millis();
      dataLoadFailure++;
      // Right after a reset a failed first fetch just leaves the startup screen up (see the rail
      // loop's matching handler); the "no data" screen only appears after several failures in a row.
      if (noDataLoaded) { if (++noDataFailureStreak >= 4) showNoDataScreen(); } else drawUndergroundBoard();
    } else if (lastUpdateResult == UPD_UNAUTHORISED) {
      showTokenErrorScreen();   // and carry on - see showTokenErrorScreen()/nextFetchDelay() for why this must not hang
    } else {
      dataLoadFailure++;
    }
  }

  // Letbane: redraw the primary rows periodically so the "due soon" blink actually animates -
  // nothing else in this loop repaints them on a fast enough cadence when idle between fetches.
  if (boardMode == MODE_LETBANE && !isScrollingPrimary && !isSleeping && station.numServices && millis() > letbaneBlinkTimer) {
    letbaneBlinkTimer = millis() + 500;
    // Remove a tram 60 seconds after it left (see dropDepartedLetbane()) and move the next ones up.
    if (dropDepartedLetbane()) {
      if (!isScrollingService) serviceTimer = millis();   // let the rotating third row pick up the shifted list
      if (station.numServices < 2) blankArea(0,ULINE2-1,256,13);   // the second row has nothing to show any more
      if (!station.numServices) {
        // Nothing left locally before the next refresh lands - say so rather than show "no planned departures".
        setTubeFont();
        blankArea(0,ULINE1,256,ULINE3-ULINE1);
        centreText("Opdaterer afgange...",ULINE1-1+LETBANE_DY);
        u8g2.updateDisplayArea(0,1,32,6);
        requestEarlyFetch();   // bounded: at most one per 45 seconds
      }
    }
    if (station.numServices) {
      drawUndergroundService(0,ULINE1,(showTubeCurrentLocation && isShowingVia && station.origin[0]));
      if (station.numServices>1) drawUndergroundService(1,ULINE2);
      u8g2.updateDisplayArea(0,1,32,6); // wide enough to cover both primary rows, not just row 0
    }
  }

  // Check if we're showing currentLocation
  if (showTubeCurrentLocation && millis()>viaTimer) {
    if (station.numServices && station.origin[0] && !isSleeping && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
      isShowingVia = !isShowingVia;
      drawUndergroundService(0,ULINE1,isShowingVia);
      u8g2.updateDisplayArea(0,1,32,3);
      if (isShowingVia) viaTimer = millis()+3000; else viaTimer = millis()+8000;
    }
  }

  // Scrolling the additional services
  if (millis()>serviceTimer && !isScrollingService && !isSleeping && !noDataLoaded && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
    if (station.numServices<=2 && numMessages<=1 && (numMessages==0 || attributionScrolled)) {
      // Nothing (or just one already-scrolled message) to show, so hold static. (Letbane can now
      // have zero messages, since the mandatory attribution was removed.)
      serviceTimer = millis() + 30000;
    } else {
      // Need to change to the next service or message if there is one
      attributionScrolled = true;
      prevService = line3Service;
      line3Service++;
      scrollServiceYpos=11;
      scrollStopsXpos=0;
      isScrollingService = true;
      if (line3Service>=station.numServices) {
        // Showing the messages
        prevMessage = currentMessage;
        prevScrollStopsLength = scrollStopsLength;  // Save the length of the previous message
        currentMessage++;
        if (currentMessage>=numMessages) {
          if (station.numServices>2) {
            line3Service=2;
            currentMessage=-1; // Rollover back to services
          } else {
            line3Service = station.numServices;
            currentMessage=0;
          }
        }
        scrollStopsLength = getMixedStringWidth(line2[currentMessage],LETBANE_ACCENT);
      } else {
        scrollStopsLength=SCREEN_WIDTH;
      }
    }
  }

  if (isScrollingService && millis()>serviceTimer && !isSleeping) {
    blankArea(0,ULINE3-1,256,13);
    if (scrollServiceYpos) {
      // we're scrolling up the message initially
      u8g2.setClipWindow(0,ULINE3-1,256,ULINE3+12);
      // Was the previous display a service?
      if (prevService<station.numServices) {
        drawUndergroundService(prevService,scrollServiceYpos+ULINE3-13);
      } else {
        // if the previous message didn't scroll then we need to scroll it up off the screen
        if (prevScrollStopsLength && prevScrollStopsLength<256) centreMixedText(line2[prevMessage],scrollServiceYpos+ULINE3-13+LETBANE_DY,LETBANE_ACCENT);
      }
      // Is this entry a service?
      if (line3Service<station.numServices) {
        drawUndergroundService(line3Service,scrollServiceYpos+ULINE3-1);
      } else {
        if (scrollStopsLength<256) centreMixedText(line2[currentMessage],scrollServiceYpos+ULINE3-2+LETBANE_DY,LETBANE_ACCENT); // Centre text if it fits
        else drawMixedStr(0,scrollServiceYpos+ULINE3-2+LETBANE_DY,line2[currentMessage],LETBANE_ACCENT);
      }
      u8g2.setMaxClipWindow();
      scrollServiceYpos--;
      if (scrollServiceYpos==0) {
        if (line3Service<station.numServices) {
          serviceTimer=millis()+3500;
          isScrollingService=false;
        } else {
          serviceTimer=millis()+500;
        }
      }
    } else {
      // we're scrolling left
      if (scrollStopsLength<256) centreMixedText(line2[currentMessage],ULINE3-1+LETBANE_DY,LETBANE_ACCENT); // Centre text if it fits
      else drawMixedStr(scrollStopsXpos,ULINE3-1+LETBANE_DY,line2[currentMessage],LETBANE_ACCENT);
      if (scrollStopsLength < 256) {
        // we don't need to scroll this message, it fits so just set a longer timer
        serviceTimer=millis()+3000;
        isScrollingService=false;
      } else {
        scrollStopsXpos--;
        if (scrollStopsXpos < -scrollStopsLength) {
          isScrollingService=false;
          serviceTimer=millis()+500;  // pause before next message
        }
      }
    }
  }

  if (isScrollingPrimary && !isSleeping) {
    blankArea(0,ULINE1,256,ULINE3-ULINE1);
    fullRefresh = true;
    // we're scrolling the primary service(s) into view
    u8g2.setClipWindow(0,ULINE1-1,256,ULINE1+12);
    if (station.numServices) drawUndergroundService(0,scrollPrimaryYpos+ULINE1-1);
    else centreText("Der er ingen planlagte afgange fra denne station.",scrollPrimaryYpos+ULINE1-1+LETBANE_DY);
    if (station.numServices>1) {
      u8g2.setClipWindow(0,ULINE2-1,256,ULINE2+12);
      drawUndergroundService(1,scrollPrimaryYpos+ULINE2-1);
    }
    u8g2.setMaxClipWindow();
    scrollPrimaryYpos--;
    if (scrollPrimaryYpos==0) {
      isScrollingPrimary=false;
    }
  }

  if (!isSleeping) {
    // Check if the clock should be updated
    drawCurrentTimeUG();

    delayMs = frameTimeTube - (millis()-refreshTimer);
    if (delayMs>0) delay(delayMs);
    if (fullRefresh) u8g2.updateDisplayArea(0,1,32,6); else u8g2.updateDisplayArea(0,5,32,2);
    refreshTimer=millis();
  }
}

//
// Processing loop for Bus Departures board
//
void busDeparturesLoop() {
  bool fullRefresh = false;

  if (millis()>nextDataUpdate && !fetchInProgress && !fetchComplete && !isSleeping && wifiConnected) {
    if (!firstLoad) showUpdateIcon(true);
    // Initiate a background update on Core 0
    fetchMode = FETCH_BOARD;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
    if (firstLoad) waitForFirstLoad();
    if (lastUpdateResult == UPD_NO_CHANGE) lastUpdateResult = UPD_SUCCESS;
  }

  if (fetchComplete && updateIconVisible) showUpdateIcon(false);

  if (fetchComplete && lastUpdateResult == UPD_NO_CHANGE) {
    fetchComplete=false;
    updateBusDepartures();
    // Draw the primary service line(s)
    if (station.numServices) {
      drawBusService(0,ULINE1,busDestX);
      if (station.numServices>1) drawBusService(1,ULINE2,busDestX);
    } else {
      setSmallFont();
      blankArea(0,ULINE1,256,ULINE3-ULINE1);
      centreText("Der er ingen planlagte afgange fra dette stoppested.",ULINE1-1);
    }
    fullRefresh = true;
  }

  if (fetchComplete && !fetchInProgress && lastUpdateResult != UPD_NO_CHANGE && !isScrollingService && !isScrollingPrimary && !isSleeping) {   // !fetchInProgress: see departureBoardLoop()
    fetchComplete = false;
    if (lastUpdateResult == UPD_SUCCESS) {
      updateBusDepartures();
      drawBusDeparturesBoard();
    } else if (lastUpdateResult == UPD_DATA_ERROR || lastUpdateResult == UPD_TIMEOUT || lastUpdateResult == UPD_HTTP_ERROR) {
      lastLoadFailure = millis();
      dataLoadFailure++;
      // Right after a reset a failed first fetch just leaves the startup screen up (see the rail
      // loop's matching handler); the "no data" screen only appears after several failures in a row.
      if (noDataLoaded) { if (++noDataFailureStreak >= 4) showNoDataScreen(); } else drawBusDeparturesBoard();
    } else if (lastUpdateResult == UPD_UNAUTHORISED) {
      showTokenErrorScreen();   // and carry on - see showTokenErrorScreen()/nextFetchDelay() for why this must not hang
    } else {
      dataLoadFailure++;
    }
  }

  // Scrolling the additional services
  if (millis()>serviceTimer && !isScrollingPrimary && !isScrollingService && !isSleeping && !noDataLoaded && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR) {
    // Need to change to the next service if there is one
    if (station.numServices<=2 && messages.numMessages<=1) {
      // There's nothing (or just one message) to scroll in, so hold static. (<=1, not ==1,
      // since DK Bus can have zero messages now that the mandatory attribution was removed.)
      serviceTimer = millis() + 10000;
      line3Service=station.numServices;
    } else {
      // Need to change to the next service or message
      prevService = line3Service;
      line3Service++;
      scrollServiceYpos=11;
      isScrollingService = true;
      if (line3Service>=station.numServices) {
        // Showing the messages
        prevMessage = currentMessage;
        currentMessage++;
        if (currentMessage>=messages.numMessages) {
          if (station.numServices>2) {
            line3Service = 2;
            currentMessage=-1; // Rollover back to services
          } else {
            line3Service = station.numServices;
            currentMessage=0;
          }
        }
      }
    }
  }

  if (isScrollingService && millis()>serviceTimer && !isSleeping) {
    if (scrollServiceYpos) {
      blankArea(0,ULINE3,256,10);
      // we're scrolling up the message
      u8g2.setClipWindow(0,ULINE3,256,ULINE3+10);
      // Was the previous display a service?
      if (prevService<station.numServices) {
        drawBusService(prevService,scrollServiceYpos+ULINE3-13,busDestX);
      } else {
        // Scrolling up the previous message
        centreMixedText(line2[prevMessage],scrollServiceYpos+ULINE3-13,u8g2_font_6x10_tf);
      }
      // Is this entry a service?
      if (line3Service<station.numServices) {
        drawBusService(line3Service,scrollServiceYpos+ULINE3-1,busDestX);
      } else {
        centreMixedText(line2[currentMessage],scrollServiceYpos+ULINE3-2,u8g2_font_6x10_tf);
      }
      u8g2.setMaxClipWindow();
      scrollServiceYpos--;
      if (scrollServiceYpos==0) {
        serviceTimer = millis()+2800;
        if (station.numServices<=2) serviceTimer+=3000;
      }
    } else isScrollingService=false;
  }

  if (isScrollingPrimary && !isSleeping) {
    blankArea(0,ULINE1,256,ULINE3-ULINE1+10);
    fullRefresh = true;
    // we're scrolling the primary service(s) into view
    u8g2.setClipWindow(0,ULINE1,256,ULINE1+10);
    if (station.numServices) drawBusService(0,scrollPrimaryYpos+ULINE1-1,busDestX);
    else centreText("Der er ingen planlagte afgange fra dette stoppested.",scrollPrimaryYpos+ULINE1-1);
    if (station.numServices>1) {
      u8g2.setClipWindow(0,ULINE2,256,ULINE2+10);
      drawBusService(1,scrollPrimaryYpos+ULINE2-1,busDestX);
    }
    if (station.numServices>2) {
      u8g2.setClipWindow(0,ULINE3,256,ULINE3+10);
      drawBusService(2,scrollPrimaryYpos+ULINE3-1,busDestX);
    }
    u8g2.setMaxClipWindow();
    scrollPrimaryYpos--;
    if (scrollPrimaryYpos==0) {
      isScrollingPrimary=false;
      serviceTimer = millis()+2800;
    }
  }

  if (!isSleeping) {
    // just use the Tube clock for bus mode
    if (drawCurrentTimeUG()) setSmallFont();

    delayMs = frameTimeBus - (millis()-refreshTimer);
    if (delayMs>0) delay(delayMs);
    if (fullRefresh) u8g2.updateDisplayArea(0,1,32,6); else u8g2.updateDisplayArea(0,5,32,2);
    refreshTimer=millis();
  }
}

// Fills 'matches' with the indices into station.service[] whose stopArea starts with
// 'groupPrefix' (e.g. "OBC Nord" matches both "OBC Nord Plads H" and "OBC Nord Plads I"), in the
// order they already appear (station.service[] is time-sorted). Returns how many were found.
// Case-insensitive substring search (avoids strcasestr, which isn't universally available).
static bool containsCaseInsensitive(const char* haystack, const char* needle) {
  if (!haystack[0] || !needle[0]) return false;
  size_t hLen = strlen(haystack), nLen = strlen(needle);
  if (nLen > hLen) return false;
  for (size_t i=0; i<=hLen-nLen; i++) {
    size_t j=0;
    while (j<nLen && tolower((unsigned char)haystack[i+j])==tolower((unsigned char)needle[j])) j++;
    if (j==nLen) return true;
  }
  return false;
}

// A departure whose destination is itself Odense/OBC is one terminating there rather than actually
// going anywhere from this stand - not useful to show on a board meant to tell you where you can
// travel to, so these are filtered out of every group.
static bool isTerminatingAtOdense(const char *destination) {
  return containsCaseInsensitive(destination,"Odense") || containsCaseInsensitive(destination,"OBC");
}

int findOdenseGroupMatches(const char *groupPrefix, int *matches) {
  int count = 0;
  size_t prefixLen = strlen(groupPrefix);
  for (int i=0;i<station.numServices && count<MAXBOARDSERVICES;i++) {
    if (strncmp(station.service[i].stopArea,groupPrefix,prefixLen)==0 && !isTerminatingAtOdense(station.service[i].destination)) matches[count++] = i;
  }
  return count;
}

// Draws the departure at 'matches[matchIndex]' (wrapped to matchCount, or a "no departures" message
// if matchCount is 0) for 'group', at row y - not necessarily the group's own resting row, so the
// scroll-in transition below can use this to draw both the outgoing and incoming departure at
// animated y offsets. Shows the stand letter ("Plads H") in place of the platform/track field
// regular bus departures don't otherwise carry - Ejlskovsgade has no stands, so it's simply omitted
// there. Caller is responsible for blanking/clipping - this only draws.
void drawOdenseGroupServiceAt(int group, int *matches, int matchCount, int matchIndex, int y) {
  setSmallFont();
  if (matchCount==0) {
    char msg[48];
    sprintf(msg,"%s: ingen planlagte afgange",odenseGroupPrefix[group]);
    centreMixedText(msg,y-1,u8g2_font_6x10_tf);
    return;
  }
  if (matchIndex>=matchCount) matchIndex = 0;
  rdService &svc = station.service[matches[matchIndex]];

  // Abbreviated group location in place of "Bus" as the line's prefix, e.g. "OBC N 35" instead of
  // "Bus 35" - identifies which of the three areas this line is even without tracking screen
  // position, and the route number alone (without "Bus") saves space for it.
  const char *routeNum = svc.via;
  if (strncmp(routeNum,"Bus ",4)==0) routeNum += 4;
  char label[24];
  sprintf(label,"%s %s",odenseGroupLabel[group],routeNum);
  int destPos = u8g2.drawStr(0,y-1,label) + 6;

  // Scheduled time plus a "+X" delay suffix (e.g. "14:32+5") instead of "Forventet HH:MM", which
  // took up too much space on this board. Cancelled still shows "Aflyst" plainly; on-time shows
  // just the scheduled time with no suffix at all (no need for "Rettidig").
  char etd[16];
  if (svc.isCancelled) {
    strcpy(etd,svc.etd); // "Aflyst"
  } else if (isDigit(svc.etd[0])) {
    int schedH,schedM,realH,realM;
    sscanf(svc.sTime,"%d:%d",&schedH,&schedM);
    sscanf(svc.etd,"%d:%d",&realH,&realM);
    int deltaMin = (realH*60+realM) - (schedH*60+schedM);
    if (deltaMin < -60) deltaMin += 1440; // midnight rollover
    else if (deltaMin < 0) deltaMin = 0;  // small negative from clock drift - treat as on time
    if (deltaMin > 0) sprintf(etd,"%s+%d",svc.sTime,deltaMin);
    else strcpy(etd,svc.sTime);
  } else {
    strcpy(etd,svc.sTime); // "Rettidig" (on time) - just the scheduled time
  }
  int etdWidth = getStringWidth(etd) + 6;
  u8g2.drawStr(SCREEN_WIDTH-etdWidth,y-1,etd);
  int spaceAvailable = SCREEN_WIDTH-destPos-etdWidth-6;

  const char *pladsPos = strstr(svc.stopArea,"Plads ");
  if (pladsPos) {
    char plads[16];
    sprintf(plads,"Plads %s",pladsPos+6);
    int pladsWidth = getStringWidth(plads) + 7;
    u8g2.drawStr(SCREEN_WIDTH-etdWidth-pladsWidth,y-1,plads);
    spaceAvailable -= pladsWidth;
  }

  char clipDestination[MAXLOCATIONSIZE+5];
  strcpy(clipDestination,svc.destination);
  drawScrollingDestination(odenseGroupDestScroll[group],clipDestination,destPos,y-1,spaceAvailable,u8g2_font_6x10_tf,y,y+9);
}

// Static (non-animated) draw of one Odense line at its own resting row - used for the full-board
// redraw and for ping-pong-only ticks once a line is at rest (see odenseBusLoop()). Flipping to a
// new departure goes through the scroll-in transition in odenseBusLoop() instead of this.
void drawOdenseGroupLine(int group) {
  int y = odenseGroupY[group];
  blankArea(0,y,256,9);
  int matches[MAXBOARDSERVICES];
  int matchCount = findOdenseGroupMatches(odenseGroupPrefix[group],matches);
  drawOdenseGroupServiceAt(group,matches,matchCount,odenseGroupIndex[group],y);
}

// Full (re)draw of the Odense bus board: header plus all three group lines, from scratch. Called on
// every data refresh, and once when first switching into this view.
void drawOdenseBusBoard() {
  if (firstLoad) {
    u8g2.clearBuffer();
    configDayNight();
    firstLoad=false;
  }
  drawStationHeader(locationName,"",locationFilter,0);
  for (int g=0;g<3;g++) {
    odenseGroupIndex[g] = 0;
    odenseGroupTimer[g] = millis() + 5000;
    odenseIsScrolling[g] = false; // in case a data refresh lands mid-transition
    drawOdenseGroupLine(g);
  }
  u8g2.sendBuffer();
}

// Odense St. bus board loop - see the odenseGroup* globals' comment for what this is and why it's
// separate from busDeparturesLoop() above. Mirrors that function's data-fetch/error-handling
// structure, but replaces its primary+rotating-third-slot layout with three independently-rotating
// group lines.
void odenseBusLoop() {
  if (millis()>nextDataUpdate && !fetchInProgress && !fetchComplete && !isSleeping && wifiConnected) {
    if (!firstLoad) showUpdateIcon(true);
    fetchMode = FETCH_BOARD;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
    if (firstLoad) waitForFirstLoad();
    if (lastUpdateResult == UPD_NO_CHANGE) lastUpdateResult = UPD_SUCCESS;
  }

  if (fetchComplete && updateIconVisible) showUpdateIcon(false);

  if (fetchComplete && !fetchInProgress && !isSleeping) {   // !fetchInProgress: see departureBoardLoop()
    fetchComplete = false;
    if (lastUpdateResult == UPD_SUCCESS || lastUpdateResult == UPD_NO_CHANGE) {
      if (lastUpdateResult == UPD_SUCCESS) updateBusDepartures();
      drawOdenseBusBoard();
    } else if (lastUpdateResult == UPD_DATA_ERROR || lastUpdateResult == UPD_TIMEOUT || lastUpdateResult == UPD_HTTP_ERROR) {
      lastLoadFailure = millis();
      dataLoadFailure++;
      // Right after a reset a failed first fetch just leaves the startup screen up (see the rail
      // loop's matching handler); the "no data" screen only appears after several failures in a row.
      if (noDataLoaded) { if (++noDataFailureStreak >= 4) showNoDataScreen(); } else drawOdenseBusBoard();
    } else if (lastUpdateResult == UPD_UNAUTHORISED) {
      showTokenErrorScreen();   // and carry on - see showTokenErrorScreen()/nextFetchDelay() for why this must not hang
    } else {
      dataLoadFailure++;
    }
  }

  // Each group's line independently flips to its next departure every few seconds - sliding the
  // outgoing departure up and out while the incoming one slides up into its place, exactly like the
  // rotating "other departures" line on the DK Tog board (see the matching isScrollingService block
  // in departureBoardLoop()) - and separately ping-pong scrolls its own destination when at rest, if
  // that doesn't fit (see drawScrollingDestination()).
  if (!isSleeping && lastUpdateResult!=UPD_UNAUTHORISED && lastUpdateResult!=UPD_DATA_ERROR && !noDataLoaded) {
    for (int g=0;g<3;g++) {
      if (!odenseIsScrolling[g] && millis()>=odenseGroupTimer[g]) {
        int matches[MAXBOARDSERVICES];
        int matchCount = findOdenseGroupMatches(odenseGroupPrefix[g],matches);
        if (matchCount>1) {
          // Only animate a slide when there's actually a different departure to flip to.
          odensePrevIndex[g] = odenseGroupIndex[g];
          odenseGroupIndex[g] = (odenseGroupIndex[g]+1) % matchCount;
          odenseScrollYpos[g] = 10;
          odenseIsScrolling[g] = true;
        }
        odenseGroupTimer[g] = millis() + 5000;
      }

      if (odenseIsScrolling[g]) {
        int y = odenseGroupY[g];
        int matches[MAXBOARDSERVICES];
        int matchCount = findOdenseGroupMatches(odenseGroupPrefix[g],matches);
        blankArea(0,y-1,256,11);
        // suppressDestScrolling makes the destination drawing inside drawOdenseGroupServiceAt() fall
        // back to plain truncation for these two calls - see the matching comment in
        // departureBoardLoop()'s isScrollingService block for why.
        u8g2.setClipWindow(0,y-1,256,y+10);
        suppressDestScrolling = true;
        drawOdenseGroupServiceAt(g,matches,matchCount,odensePrevIndex[g],odenseScrollYpos[g]+y-12);
        drawOdenseGroupServiceAt(g,matches,matchCount,odenseGroupIndex[g],odenseScrollYpos[g]+y-1);
        suppressDestScrolling = false;
        u8g2.setMaxClipWindow();
        odenseScrollYpos[g]--;
        if (odenseScrollYpos[g]==0) odenseIsScrolling[g]=false;
      } else if (odenseGroupDestScroll[g].active && millis()>=odenseGroupDestScroll[g].nextStep) {
        drawOdenseGroupLine(g);
      }
    }
  }

  if (!isSleeping) {
    if (drawCurrentTimeUG()) setSmallFont();
    delayMs = frameTimeBus - (millis()-refreshTimer);
    if (delayMs>0) delay(delayMs);
    u8g2.updateDisplayArea(0,1,32,6);
    refreshTimer=millis();
  }
}

// Number of real calendar days in year/month0 (month0: 0=January, matching struct tm's tm_mon) -
// only needed to size the "seconds left in this month" calculation below, so leap Februaries are the
// only case that actually matters here.
static int daysInMonth(int year, int month0) {
  static const int dim[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (month0 == 1) { // February
    bool leap = (year%4==0 && (year%100!=0 || year%400==0));
    return leap ? 29 : 28;
  }
  return dim[month0];
}

// Loads apiUsageThisMonth from "/apiusage.json" if it exists AND covers the calendar month/year
// we're in right now - a reboot partway through the month resumes counting where it left off, but
// one after the month has already rolled over starts fresh at 0 (the file's stale count is simply
// never read). Called lazily, once, the first time updateApiUsageTracking() ever runs (see
// apiUsageYear's own "-1 = not yet loaded" comment) rather than from setup() - by the time the very
// first fetch cycle completes, NTP has long since set timeinfo, so there's no ordering hazard to
// managing this alongside the rest of loadConfig()'s boot sequence.
void loadApiUsage() {
  apiUsageYear = timeinfo.tm_year+1900;
  apiUsageMonth = timeinfo.tm_mon;
  apiUsageThisMonth = 0;
  if (LittleFS.exists("/apiusage.json")) {
    JsonDocument doc;
    if (!deserializeJson(doc, loadFile("/apiusage.json"))) {
      if (doc["year"].is<int>() && doc["month"].is<int>() &&
          doc["year"].as<int>()==apiUsageYear && doc["month"].as<int>()==apiUsageMonth) {
        apiUsageThisMonth = doc["count"] | 0;
      }
    }
  }
}

void saveApiUsage() {
  JsonDocument doc;
  doc["year"] = apiUsageYear;
  doc["month"] = apiUsageMonth;
  doc["count"] = apiUsageThisMonth;
  String out;
  serializeJson(doc, out);
  saveFile("/apiusage.json", out);
  apiUsageLastSaveMillis = millis();
}

// Rolls the usage counter over on a genuine calendar-month change (detected purely from the board's
// own NTP-synced clock - Rejseplanen's API gives no usage/reset signal of its own, see this whole
// feature's top-level comment by apiBudgetPacingEnabled's declaration), adds whatever new requests
// rejseplanenClient has sent since this last ran, and persists the running total - but only at most
// once a minute, regardless of how often fetches happen, so a month of pacing (however slow) doesn't
// turn into a month of writing this same tiny file over and over. Losing the last <1 minute of
// increments to an unclean reboot only makes pacing marginally more conservative for one cycle
// afterwards, never risks the real total drifting over budget.
//
// Reads timeinfo without taking any lock, even though this runs on Core 0 (fetchDeparturesTask - see
// its own pinning) while timeinfo is only ever written from Core 1's loop(): every field read here is
// a single plain int, the write side updates it at most 10x/second, and this runs at most once every
// tens of seconds - the odds of observing a genuinely torn struct are tiny, and the entire feature
// only cares about minute/day-scale accuracy, so even that rare case is harmless. Not worth a mutex
// for the same reason nothing else in this file bothers locking timeinfo either.
void updateApiUsageTracking() {
  if (apiUsageYear == -1) {
    loadApiUsage();
    apiUsageLastSeenCount = rejseplanenData.getApiRequestCount();
    return; // baseline just established - nothing to diff against yet this cycle
  }
  if (timeinfo.tm_year+1900 != apiUsageYear || timeinfo.tm_mon != apiUsageMonth) {
    apiUsageYear = timeinfo.tm_year+1900;
    apiUsageMonth = timeinfo.tm_mon;
    apiUsageThisMonth = 0;
  }
  unsigned long currentCount = rejseplanenData.getApiRequestCount();
  unsigned long delta = currentCount - apiUsageLastSeenCount;
  apiUsageLastSeenCount = currentCount;
  apiUsageThisMonth += delta;
  if (delta && millis()-apiUsageLastSaveMillis > 60000) saveApiUsage();
}

// Returns the interval nextFetchDelay() should use to keep this month's Rejseplanen usage under
// apiMonthlyBudget by month-end - 0 when pacing shouldn't override anything (disabled, or no budget
// configured), which nextFetchDelay() treats as "just use apiRefreshRate" unpaced. Recomputed fresh
// every call from the current usage/date rather than following a precomputed schedule, so it's
// automatically self-correcting: a burst of calling-at fetches (DK Rail/Metro have no line+direction
// cache to smooth those out the way S-tog's does) that eats extra budget this cycle makes the very
// next call here stretch further out on its own, with no separate reconciliation logic needed.
unsigned long computePacedIntervalMs() {
  if (!apiBudgetPacingEnabled || apiMonthlyBudget==0) return 0;
  // Pace to 95%, not 100%, of the configured budget - the reserved 5% is headroom for exactly that
  // kind of unpredictable calling-at overhead, so it can't tip the real total over whatever number
  // Rejseplanen actually enforces.
  long remaining = (long)(apiMonthlyBudget*95/100) - (long)apiUsageThisMonth;
  if (remaining <= 0) return (unsigned long)MAX_PACED_INTERVAL_SEC * 1000UL; // budget's gone - hold at the slowest pace until the month rolls over
  int dim = daysInMonth(timeinfo.tm_year+1900, timeinfo.tm_mon);
  long secondsElapsedToday = timeinfo.tm_hour*3600L + timeinfo.tm_min*60L + timeinfo.tm_sec;
  long secondsRemainingInMonth = (long)(dim - timeinfo.tm_mday)*86400L + (86400L - secondsElapsedToday);
  if (secondsRemainingInMonth < 60) secondsRemainingInMonth = 60; // guard the divide right at month-end
  long targetIntervalSec = secondsRemainingInMonth / remaining;
  if (targetIntervalSec < MIN_PACED_INTERVAL_SEC) targetIntervalSec = MIN_PACED_INTERVAL_SEC;
  if (targetIntervalSec > MAX_PACED_INTERVAL_SEC) targetIntervalSec = MAX_PACED_INTERVAL_SEC;
  return (unsigned long)targetIntervalSec * 1000UL;
}

// How long to wait before the NEXT scheduled fetch attempt, called right after this one's result
// is known. Normally the full configured apiRefreshRate - but if this attempt just failed (a
// network/API hiccup, not a real "nothing changed" result) AND there's currently no good data on
// screen (station.numServices==0), waiting out the full interval before trying again leaves the
// board visibly empty for up to that whole time. The numServices==0 case isn't just "board never
// loaded yet" - promoteNextService() (see its own comment) also zeroes it locally when a departed
// service's replacement isn't known yet, normally self-healing within moments via its own immediate
// refetch trigger - but if THAT retry then also hits a transient hiccup, without this it would fall
// straight back to the slow, minutes-apart cadence and sit there looking broken for a full cycle.
// Retrying quickly instead means a transient failure usually clears within a handful of seconds. This
// fast-retry path deliberately ignores budget pacing - it's rare and self-limiting (either the board
// recovers in a few cycles or falls back to the paths below), and overriding even this to protect the
// budget would risk leaving the board looking genuinely broken for a long stretch right when pacing
// is tightest (late in the month, budget nearly spent).
unsigned long nextFetchDelay() {
  updateApiUsageTracking();
  bool isFailure = (lastUpdateResult==UPD_HTTP_ERROR || lastUpdateResult==UPD_TIMEOUT ||
                     lastUpdateResult==UPD_NO_RESPONSE || lastUpdateResult==UPD_DATA_ERROR ||
                     lastUpdateResult==UPD_INCOMPLETE);
  // Only the first few failures in a row get the fast retry. Unbounded, a longer problem (Rejseplanen
  // down, or this board's own heap too fragmented to complete a request - 208 failures in 2.5 hours
  // was seen exactly like that) would keep sending a request every few seconds, ignoring the monthly
  // budget entirely and burning real quota on attempts that are failing anyway. After the third in a
  // row it falls back to the normal (budget-paced) interval, which is also gentler on a struggling
  // network or heap. Any success resets the count.
  static uint8_t consecutiveFailures = 0;
  if (isFailure) { if (consecutiveFailures < 255) consecutiveFailures++; } else consecutiveFailures = 0;
  if (isFailure && station.numServices==0 && consecutiveFailures <= 3) return 5000UL;
  // Access denied: retry, but slowly. If the key really is invalid every retry fails identically, so
  // keep them cheap (144 a day); if it was a transient rejection, the board is back within minutes.
  if (lastUpdateResult == UPD_UNAUTHORISED) return 600000UL;
  // Trafiklab: its own, much larger quota (100,000 a month on the free tier) and the Danish budget pacer does not
  // apply. Its answers are cached server-side for 60 seconds, so asking more often than that gains nothing.
  if (boardMode == MODE_SE_METRO) return apiRefreshRate < 60000 ? 60000UL : (unsigned long)apiRefreshRate;
  unsigned long pacedMs = computePacedIntervalMs();
  return pacedMs > (unsigned long)apiRefreshRate ? pacedMs : (unsigned long)apiRefreshRate;
}

// The Core 0 Background Task
void fetchDeparturesTask(void *pvParameters) {
  while(true) {
    // Put task to sleep until triggered by Core 1
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    // Perform the requested data update...
    fetchInProgress = true;
    switch (fetchMode) {
      case FETCH_BOARD:
        switch (boardMode) {
          case MODE_DKRAIL:
            lastUpdateResult = rejseplanenData.fetchDepartures(&station,&messages,locationCode,rejseplanenKey,maxTogServices,dkProducts,true,dkCallingStopId,nrTimeOffset,false,false,true);   // true: stop lists come inside the board response (passlist) - see stopsInBoard
            nextDataUpdate = millis()+nextFetchDelay();
            break;
          case MODE_LETBANE:
            lastUpdateResult = rejseplanenData.fetchDepartures(&station,&messages,locationCode,rejseplanenKey,DKRAIL_LETBANE_MAX_SERVICES,LETBANE_PRODUCTS,false,"",0);
            nextDataUpdate = millis()+nextFetchDelay();
            break;
          case MODE_DKBUS:
            lastUpdateResult = rejseplanenData.fetchDepartures(&station,&messages,locationCode,rejseplanenKey,MAXBOARDSERVICES,DKBUS_PRODUCTS,false,"",0);
            nextDataUpdate = millis()+nextFetchDelay();
            break;
          case MODE_STOG:
            // Own dedicated board - always S-tog-only (no product checkboxes to read), and no
            // calling-direction filter of its own (that's a DK Rail-only config field) so calling
            // points are fetched unfiltered from whichever service is first.
            // useLineDirCache=true here only - S-tog's calling points are a property of the
            // line+direction, confirmed identical across many real trips minutes apart, so once
            // known for a combo it's reused for every future departure on it with no fetch at all.
            // See rejseplanenClient.h's LineDirCallingEntry for why this is scoped to S-tog only.
            lastUpdateResult = rejseplanenData.fetchDepartures(&station,&messages,locationCode,rejseplanenKey,DKRAIL_LETBANE_MAX_SERVICES,STOG_PRODUCTS,true,"",nrTimeOffset,true);
            nextDataUpdate = millis()+nextFetchDelay();
            break;
          case MODE_METRO:
            // Own dedicated board, same shape as MODE_STOG above: no product checkboxes, no
            // calling-direction filter. Calling-at works differently for Metro than anywhere else -
            // the departure board gives Metro an EMPTY journey reference, so rejseplanenClient looks
            // one up through the trip planner first (see getCallingForService()) - but that costs two
            // requests per line+direction combo, which is exactly what the line+direction cache is
            // for: useLineDirCache=true, same as S-tog, so each combo is looked up about once a day
            // however often it departs. metroOnly=true makes finaliseDepartureRecord() discard
            // anything that isn't actually a Metro service, as a guard against a stop id shared with
            // other products.
            lastUpdateResult = rejseplanenData.fetchDepartures(&station,&messages,locationCode,rejseplanenKey,DKRAIL_LETBANE_MAX_SERVICES,METRO_PRODUCTS,true,"",nrTimeOffset,true,true);
            nextDataUpdate = millis()+nextFetchDelay();
            break;
          case MODE_SE_METRO:
            // Stockholm tunnelbana via Trafiklab: tunnelbana departures only, plus the stops after this station
            // for the first two (looked up per trip, then cached per line+direction - see trafiklabClient.h).
            { trafiklabClient *c = tl();
              lastUpdateResult = c ? c->fetchDepartures(&station,&messages,locationCode,trafiklabKey,DKRAIL_LETBANE_MAX_SERVICES,true,true) : UPD_NO_RESPONSE; }
            nextDataUpdate = millis()+nextFetchDelay();
            break;
        }
        if (lastUpdateResult == UPD_SUCCESS || lastUpdateResult == UPD_NO_CHANGE) lastFetchOkMillis = millis();
        fetchComplete = true;
        break;

      case FETCH_WEATHER:
        // Update the weather forecast
        lastWeatherUpdateResult = currentWeather.updateWeather(openWeatherMapApiKey, locationLat, locationLon);
        nextWeatherUpdate = millis() + WEATHERUPDATEINTERVAL; // update every 20 mins
        weatherFetchComplete = true;
        break;

      case FETCH_RSS:
        // Update the RSS headlines
        lastRssUpdateResult=rss.loadFeed(rssURL);
        nextRssUpdate = millis() + RSSUPDATEINTERVAL;
        rssFetchComplete = true;
        break;
    }

    // Signal to Core 1 that the fetch is complete
    fetchInProgress = false;
  }
}

//
// Setup code
//
void setup(void) {

  u8g2.begin();                       // Start the OLED panel
  u8g2.setContrast(brightness);       // Initial brightness
  u8g2.setDrawColor(1);               // Only a monochrome display, so set the colour to "on"
  u8g2.setFontMode(1);                // Transparent fonts
  u8g2.setFontRefHeightAll();         // Count entire font height
  u8g2.setFontPosTop();               // Reference from top
  u8g2.setFont(NatRailTall12);

  bool isFSMounted = LittleFS.begin(true);    // Start the File System, format if necessary
  strcpy(station.location,"");                // No default location
  strcpy(weatherMsg,"");                      // No weather message
  loadApiKeys();                              // Load the API keys from the apiKeys.json
  loadConfig(true,MODE_LOADCONFIG,true);      // Load the configuration settings from config.json (applyStartupMode: this is the real power-on boot)
  configDayNight();                           // Set the panel brightness to the user saved level
  if (flipScreen) u8g2.setFlipMode(1);
  u8g2.clearBuffer();
  drawStartupHeading();
  u8g2.sendBuffer();
  progressBar("Forbinder til Wi-Fi",20);
  WiFi.mode(WIFI_MODE_NULL);        // Reset the WiFi
  WiFi.setSleep(WIFI_PS_NONE);      // Turn off WiFi Powersaving
  WiFi.hostname(hostname);          // Set the hostname ("Departures Board")
  WiFi.mode(WIFI_STA);              // Enter WiFi station mode

  WiFiManager wm;                             // Start WiFiManager
  wm.setAPCallback(wmConfigModeCallback);     // Set the callback for config mode notification
  wm.setWiFiAutoReconnect(true);              // Attempt to auto-reconnect WiFi
  wm.setConnectTimeout(8);
  wm.setConnectRetries(2);
  std::vector<const char *> menu = {"wifi","exit"};
  wm.setMenu(menu);

  bool result = wm.autoConnect("Departures Board");    // Attempt to connect to WiFi (or enter interactive configuration mode)
  if (!result || wifiConfigured) {
    // Need to restart after config (cannot reuse port)
    ESP.restart();
  }

  // Wait for WiFi connection
  while (WiFi.status() != WL_CONNECTED) {
    delay(200);
  }

  // Get our IP address and store
  updateMyUrl();
  if (MDNS.begin(hostname)) {
    MDNS.addService("http","tcp",80);
  }

  wifiConnected=true;
  WiFi.setAutoReconnect(true);
  u8g2.clearBuffer();                                             // Clear the display
  drawStartupHeading();                                           // Draw the startup heading
  char ipBuff[17];
  WiFi.localIP().toString().toCharArray(ipBuff,sizeof(ipBuff));   // Get the IP address of the ESP32
  centreText(ipBuff,53);                                          // Display the IP address
  progressBar("Wi-Fi forbundet",30);
  u8g2.sendBuffer();                                              // Send to OLED panel

  // Configure the local webserver paths
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){handleRoot(request);});
  server.on("/erasewifi", HTTP_GET, [](AsyncWebServerRequest *request){handleEraseWiFi(request);});
  server.on("/factoryreset", HTTP_GET, [](AsyncWebServerRequest *request){handleFactoryReset(request);});
  server.on("/info", HTTP_GET, [](AsyncWebServerRequest *request){handleInfo(request);});
  server.on("/formatffs", HTTP_GET, [](AsyncWebServerRequest *request){handleFormatFFS(request);});
  server.on("/dir", HTTP_GET, [](AsyncWebServerRequest *request){handleFileList(request);});
  server.onNotFound([](AsyncWebServerRequest *request){handleNotFound(request);});
  server.on("/cat", HTTP_GET, [](AsyncWebServerRequest *request){handleCat(request);});
  server.on("/del", HTTP_GET, [](AsyncWebServerRequest *request){handleDelete(request);});
  server.on("/reboot", HTTP_GET, [](AsyncWebServerRequest *request){handleReboot(request);});
  server.on("/stationpicker", HTTP_GET, [](AsyncWebServerRequest *request){handleStationPicker(request);});
  server.on("/dkstationpicker", HTTP_GET, [](AsyncWebServerRequest *request){handleDkStationPicker(request);});
  server.on("/sestationpicker", HTTP_GET, [](AsyncWebServerRequest *request){handleSeStationPicker(request);});
  server.on("/firmware", HTTP_GET, [](AsyncWebServerRequest *request){handleFirmwareInfo(request);});
  server.on("/brightness", HTTP_GET, [](AsyncWebServerRequest *request){handleBrightness(request);});
  server.on("/screen.bmp", HTTP_GET, [](AsyncWebServerRequest *request) { streamScreenBMP(u8g2, request); });
  server.on("/ota", HTTP_GET, [](AsyncWebServerRequest *request){handleOtaUpdate(request);});
  server.on("/control", HTTP_GET, [](AsyncWebServerRequest *request){handleControl(request);});
  server.on("/success", HTTP_GET, [](AsyncWebServerRequest *request){request->send(200,contentTypeHtml,successPage);});

  //
  // Save settings returned by the Web GUI
  //
  server.on("/savesettings", HTTP_POST, [](AsyncWebServerRequest *request) {
    if (request->_tempObject) {
      String* body = (String*)(request->_tempObject);
      saveFile("/config.json", body->c_str());

      delete body; // Clean up memory
      request->_tempObject = nullptr;

      if ((!dkRailIsSet && !letbaneIsSet && !dkBusIsSet && !stogIsSet && !metroIsSet && !seMetroIsSet) || request->hasParam("reboot")) {
        // First time setup or base config change, we need a full reboot
        sendResponse(200,"Configuration saved. The Departures Board will now restart.",request);
        restartTimer.once(1, []() { ESP.restart(); });
      } else {
        sendResponse(200,"Configuration updated. The Departures Board will update shortly.",request);
        softResetNeeded = true;
      }
    } else {
      sendResponse(400,"Empty",request);
    }
  }, NULL, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    if (!index) {
      // First chunk: Create a String object in RAM
      request->_tempObject = new String("");
    }

    String* body = (String*)(request->_tempObject);
    for (size_t i = 0; i < len; i++) {
      body->concat((char)data[i]);
    }
  });

  //
  // Save the API keys returned from the Web GUI
  //
  server.on("/savekeys", HTTP_POST, [](AsyncWebServerRequest *request) {
    if (request->_tempObject) {
      String* body = (String*)(request->_tempObject);

      JsonDocument doc;
      bool result = true;
      String msg = "The API keys have been saved successfully.";
      DeserializationError error = deserializeJson(doc, body->c_str());
      if (!error) {
        if (!saveFile("/apikeys.json", body->c_str())) {
          msg = "Failed to save the API keys to the file system (file system corrupt or full?)";
          result = false;
        }
      } else {
        msg = "Invalid JSON format. No changes have been saved.";
        result = false;
      }

      delete body; // Clean up memory
      request->_tempObject = nullptr;

      if (result) {
        // Load/Update the API Keys in memory
        loadApiKeys();
        // If all location codes are blank we're in the setup process. If not, the keys have been changed so just reboot.
        if (!dkRailIsSet && !letbaneIsSet && !dkBusIsSet && !stogIsSet && !metroIsSet && !seMetroIsSet) {
          sendResponse(200,msg,request);
          writeDefaultConfig();
          showSetupCrsHelpScreen();
        } else {
          msg += "\n\nThe Departures Board will now restart.";
          sendResponse(200,msg,request);
          restartTimer.once(1, []() { ESP.restart(); });
        }
      } else {
        sendResponse(400,msg,request);
      }
    } else {
      sendResponse(400,"Empty",request);
    }
  }, NULL, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    if (!index) {
      // First chunk: Create a String object in RAM
      request->_tempObject = new String("");
    }

    String* body = (String*)(request->_tempObject);
    for (size_t i = 0; i < len; i++) {
      body->concat((char)data[i]);
    }
  });

  //
  // Handle uploads to LittleFS
  //
  server.on("/upload", HTTP_GET, [](AsyncWebServerRequest *request){request->send(200,contentTypeHtml,uploadPage);});
  server.on("/upload", HTTP_POST, [](AsyncWebServerRequest *request) {
    request->redirect("/success");
  }, [](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final) {
    if (!index) {
      String path = "/" + filename;
      if (LittleFS.exists(path)) LittleFS.remove(path);
      size_t fileSize = request->header("Content-Length").toInt();
      size_t availableSpace = LittleFS.totalBytes() - LittleFS.usedBytes() - 1024;

      if (fileSize > availableSpace) {
          sendResponse(507,"Insufficient storage space in File System",request);
          request->client()->close();
          return;
      }
      // First chunk: Create/Open the file and store the handle in _tempObject
      // We use a pointer to a File object so we can keep it open between chunks
      File *file = new File(LittleFS.open(path, FILE_WRITE));
      if (!*file) {
        sendResponse(500,"File System Error",request);
        request->client()->close();
        return;
      }
      request->_tempObject = file;
    }

    // If we have a valid file handle, write the current chunk
    if (len && request->_tempObject) {
      File *file = reinterpret_cast<File *>(request->_tempObject);
      file->write(data, len);
    }

    if (final && request->_tempObject) {
      // Last chunk: Close the file and clean up the pointer
      File *file = reinterpret_cast<File *>(request->_tempObject);
      file->close();
      delete file;
      request->_tempObject = nullptr;
    }
  });

  //
  // Handle manual firmware updates at /update
  //
  server.on("/update", HTTP_GET, [](AsyncWebServerRequest *request){request->send(200,contentTypeHtml,updatePage);});
  server.on("/update", HTTP_POST, [](AsyncWebServerRequest *request) {
    // Check if the Update library encountered any errors.
    bool shouldReboot = !Update.hasError();

    // Create a response. The AJAX script is just looking for a successful HTTP status.
    AsyncWebServerResponse *response = request->beginResponse((shouldReboot ? 200 : 500), "text/plain", (shouldReboot ? "OK" : "FAIL"));
    response->addHeader("Connection", "close");
    request->send(response);

    // If successful, restart the ESP32 to boot into the new firmware
    if (shouldReboot) restartTimer.once(0.5, []() { ESP.restart(); });
  }, [](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final) {
    if (!index) {
      // First chunk: Initialize the OTA Update
      // UPDATE_SIZE_UNKNOWN tells the library to just accept chunks until 'final' is true
      if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
        sendResponse(500,"Update begin failed",request);
      }
    }

    // Write chunk data to the flash memory
    if (!Update.hasError() && len) {
      if (Update.write(data, len) != len) {
        sendResponse(500,"Update write failed",request);
      }
    }

    // Final chunk: Close the OTA process
    if (final) {
      if (!Update.end(true)) {
        sendResponse(500,"Update end failed",request);
      }
    }
  });

  server.begin();     // Start the local web server

  // Check for Firmware updates?
  if (firmwareUpdates) {
    progressBar("Tjekker for firmwareopdateringer",40);
    if (ghUpdate.getLatestRelease()==UPD_SUCCESS) {
      checkForFirmwareUpdate();
    } else {
      for (int i=15;i>=0;i--) {
        showUpdateCompleteScreen("Tjek for firmwareopdatering mislykkedes","Kunne ikke hente information om seneste udgivelse.",jsonKeyBuffer.lastResultMessage,"",i,false);
        delay(1000);
      }
      u8g2.clearDisplay();
      drawStartupHeading();
      u8g2.sendBuffer();
    }
  }
  checkPostWebUpgrade();
  // First time configuration?
  if ((!dkRailIsSet && !letbaneIsSet && !dkBusIsSet && !stogIsSet && !metroIsSet && !seMetroIsSet) || (!rejseplanenKey[0] && !trafiklabKey[0])) {
    if (!apiKeys) showSetupKeysHelpScreen();
    else showSetupCrsHelpScreen();
    // First time setup mode will exit with a reboot, so just loop here forever
    while (true) { delay(10); }
  }

  configTzTime(defaultTimezone, "dk.pool.ntp.org","time.cloudflare.com","time.windows.com");
  if (timezone!="") {
    setenv("TZ",timezone.c_str(),1);
    tzset();
  }

  // Check the clock has been set successfully before continuing
  int p=50;
  int ntpAttempts=0;
  bool ntpResult=true;
  progressBar("Indstiller systemuret...",50);
  if(!getLocalTime(&timeinfo,2000)) {              // attempt to set the clock from NTP
    do {
      ntpResult = getLocalTime(&timeinfo,2000);
      ntpAttempts++;
      p+=5;
      progressBar("Indstiller systemuret...",p);
      if (p>80) p=45;
    } while ((!ntpResult) && (ntpAttempts<10));
  }
  if (!ntpResult) {
    // Sometimes NTP/UDP fails. A reboot usually fixes it.
    progressBar("Kunne ikke indstille uret. Genstarter om 5 sek.",0);
    delay(5000);
    ESP.restart();
  }
  prevUpdateCheckDay = timeinfo.tm_mday;
  sprintf(currentTime,"%02d:%02d:%02d",timeinfo.tm_hour,timeinfo.tm_min,timeinfo.tm_sec);

  // Reload settings (clock has now been set) - still the same boot sequence as the earlier
  // loadConfig(true,...) call above, so applyStartupMode stays true here too.
  loadConfig(false,MODE_LOADCONFIG,true);

  station.numServices=0;
  if (rssEnabled && boardMode!=MODE_DKBUS) {
    progressBar("Henter RSS-nyheder",60);
    updateRssFeed();
  }

  if (weatherEnabled) {
    progressBar("Henter vejrdata",64);
    updateCurrentWeather(locationLat,locationLon);
  }

  // Create the background task pinned to Core 0
  xTaskCreatePinnedToCore(
    fetchDeparturesTask,  // Task function
    "FetchTask",          // Task name
    10240,                // Stack size (CRITICAL: Needs to be large for SSL/XML)
    NULL,                 // Task parameters
    1,                    // Priority
    &fetchTaskHandle,     // Task handle
    0                     // Core 0 (Network/Background core)
  );

  if (boardMode == MODE_DKRAIL) {
      progressBar("Initialiserer Tog",70);
      startupProgressPercent=70;
  } else if (boardMode == MODE_LETBANE) {
      progressBar("Initialiserer Letbane",70);
      startupProgressPercent=70;
  } else if (boardMode == MODE_DKBUS) {
      progressBar("Initialiserer Rejseplanen Bus",70);
      startupProgressPercent=70;
  } else if (boardMode == MODE_STOG) {
      progressBar("Initialiserer S-tog",70);
      startupProgressPercent=70;
  } else if (boardMode == MODE_METRO) {
      progressBar("Initialiserer Metro",70);
      startupProgressPercent=70;
  } else if (boardMode == MODE_SE_METRO) {
      progressBar("Initierar Tunnelbana",70);
      startupProgressPercent=70;
  }
}


// What a long or double tap does, as chosen in the web configuration
void actionTap(byte action) {
  if (action == 1) {
    NSEclockIsActive = !NSEclockIsActive;       // full screen clock - a short tap hides it again
  } else if (action == 2) {
    forcedSleep = !forcedSleep;                 // screen off / on, same as /control?sleep=
    forcedSleepByTap = forcedSleep;
  }
}

void loop(void) {

  if (touchEnabled) button.updateTouchState();

  if (button.wasShortTapped()) {
    if (isSleeping) {
      if (NSEclockIsActive) NSEclockIsActive = false;
      else if (forcedSleep && forcedSleepByTap) forcedSleep = false;
      else forcedAwake = true;
    } else {
      switchToNextMode();
    }
  } else if (button.wasLongTapped()) {
    actionTap(longPressAction);
  } else if (button.wasDoubleTapped()) {
    actionTap(doublePressAction);
  }

  // Heap fragmentation self-heal. The secure fetch needs one ~20KB contiguous block (see
  // MIN_SAFE_HEAP_FOR_FETCH); after hours of TLS handshakes the free memory can still total 45KB+ yet be
  // in pieces too small for that, at which point every fetch is skipped and the board runs on stale data
  // forever (seen: largest block 2.6KB, nothing fetched for 13 minutes, until someone power-cycled it).
  // Fragmentation never clears by itself, so if it has blocked fetching for ten solid minutes, restart.
  // Checked only every 10s; the restart happens between fetches so it can't interrupt one mid-flight.
  static unsigned long lowHeapSince = 0, nextHeapCheck = 0;
  if (millis() > nextHeapCheck) {
    nextHeapCheck = millis() + 10000UL;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < MIN_SAFE_HEAP_FOR_FETCH) {
      if (!lowHeapSince) lowHeapSince = millis();
      else if (millis() - lowHeapSince > 600000UL && !fetchInProgress) ESP.restart();
    } else lowHeapSince = 0;
  }

  if (millis()-lastTimeUpdate >= 100) {
    // Update the current time
    int prevSecond = timeinfo.tm_sec;
    if (getLocalTime(&timeinfo)) {
      sprintf(currentTime,"%02d:%02d:%02d",timeinfo.tm_hour,timeinfo.tm_min,timeinfo.tm_sec);
      lastTimeUpdate = millis();
      if (millis()>3888000000 && timeinfo.tm_hour==3) ESP.restart(); // Reboot every 45 days at 3am
      if (isSleeping && (useNSEclockForSleep || NSEclockIsActive) && prevSecond != timeinfo.tm_sec) drawNSEclock();  // Update the large clock
    }
  }

  // Check for firmware updates daily if enabled
  if (dailyUpdateCheck && !fetchInProgress && millis()>fwUpdateCheckTimer) {
    fwUpdateCheckTimer = millis() + 3300000 + random(600000); // check again in 55 to 65 mins
    if (timeinfo.tm_mday != prevUpdateCheckDay) {
      if (ghUpdate.getLatestRelease()==UPD_SUCCESS) {
        checkForFirmwareUpdate();
      }
      prevUpdateCheckDay = timeinfo.tm_mday;
    }
  }

  bool wasSleeping = isSleeping;
  isSleeping = isSnoozing();

  if (isSleeping && !useNSEclockForSleep && !NSEclockIsActive && millis()>timer) {       // If the "screensaver" is active, change the screen every 8 seconds
    drawSleepingScreen();
    timer=millis() + SCREENSAVERINTERVAL;
  } else if (wasSleeping && !isSleeping) {
    // Exit sleep mode cleanly, back in the mode that was showing before the board went to sleep
    wakeMode = boardMode;
    softResetBoard(MODE_LOADCONFIG);
  } else if (isSleeping && !wasSleeping && useNSEclockForSleep && !NSEclockIsActive) u8g2.setContrast(DIMMED_BRIGHTNESS);

  bool wasNightTime = isNightTime;
  isNightTime = isItNightTime();
  if (isNightTime != wasNightTime && !isSleeping) configDayNight();

  // WiFi Status icon
  if (WiFi.status() != WL_CONNECTED && wifiConnected) {
    wifiConnected=false;
    u8g2.setFont(NatRailSmall9);
    u8g2.drawStr(0,56,"\x7F");  // No Wifi Icon
    u8g2.updateDisplayArea(0,7,1,1);
  } else if (WiFi.status() == WL_CONNECTED && !wifiConnected) {
    wifiConnected=true;
    blankArea(0,57,5,7);
    u8g2.updateDisplayArea(0,7,1,1);
    updateMyUrl();  // in case our IP changed
  }

  // Force a manual reset if we've been disconnected for more than 10 secs
  if (WiFi.status() != WL_CONNECTED && millis() > lastWiFiReconnect+10000) {
    WiFi.disconnect();
    delay(100);
    WiFi.reconnect();
    lastWiFiReconnect=millis();
  }

  switch (boardMode) {
    case MODE_DKRAIL:
      departureBoardLoop();
      break;

    case MODE_LETBANE:
      undergroundArrivalsLoop();
      break;

    case MODE_DKBUS:
      if (strcmp(locationCode,ODENSE_ST_ID)==0) odenseBusLoop(); else busDeparturesLoop();
      break;

    case MODE_STOG:
      departureBoardLoop();
      break;

    case MODE_METRO:
      departureBoardLoop();
      break;

    case MODE_SE_METRO:
      departureBoardLoop();
      break;
  }

  if (manualUpdateCheck && !fetchInProgress) doManualOtaCheck();

  if (rssEnabled && boardMode != MODE_DKBUS && millis() > nextRssUpdate && !fetchInProgress && !isSleeping && wifiConnected) {
    // Start an RSS Update on Core 0
    fetchMode = FETCH_RSS;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
  }

  if (rssFetchComplete) {
    // Background fetch has completed
    rssFetchComplete = false;
    if (lastRssUpdateResult == UPD_SUCCESS) buildRssMessage();
  }

  if (weatherEnabled && millis()>nextWeatherUpdate && !fetchInProgress && locationLat && locationLon && !isSleeping && wifiConnected) {
    // Start a weather update on Core 0
    fetchMode = FETCH_WEATHER;
    fetchInProgress = true;
    xTaskNotifyGive(fetchTaskHandle);
  }

  if (weatherFetchComplete) {
    weatherFetchComplete = false;
    if (lastWeatherUpdateResult == UPD_SUCCESS) {
      strlcpy(weatherMsg,currentWeather.currentWeatherMessage,MAXWEATHERSIZE);
    } else {
      weatherMsg[0] = '\0';
    }
  }

  if (softResetNeeded && !fetchInProgress) {
    softResetNeeded=false;
    softResetBoard(MODE_LOADCONFIG);
  }

  if ((schedulerActive || (carouselActive && numCarouselSlots>1)) && !isSleeping && !fetchInProgress && millis() > nextSchedulerCheck) {
    int nowTime = getTimeInMinutes();
    if ((activeSlotEventTime < nextSlotEventTime && nowTime >= nextSlotEventTime) || (activeSlotEventTime > nextSlotEventTime && nowTime < activeSlotEventTime && nowTime >= nextSlotEventTime)) {
      if (carouselActive) currentCarouselSlot = (currentCarouselSlot + 1) % numCarouselSlots;
      softResetBoard(MODE_LOADCONFIG);
    }
    nextSchedulerCheck = millis() + 10000;  // ten seconds
  }

}