#include "network.hpp"
#include "camera_board.hpp"
#include "esp_http_server.h"
#include "img_converters.h"
static esp_err_t capture(httpd_req_t *req) {
    camera_fb_t *frame = esp_camera_fb_get();
    if (!frame) return httpd_resp_send_500(req);
    uint8_t *jpg = nullptr;
    size_t size = 0;
    bool ok = frame2jpg(frame, 75, &jpg, &size);
    esp_camera_fb_return(frame);
    if (!ok) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, reinterpret_cast<char *>(jpg), size);
    free(jpg);
    return err;
}

static esp_err_t preview(httpd_req_t *req) {
    return httpd_resp_sendstr(req, R"html(<!doctype html><meta name="viewport" content="width=device-width">
<title>S31 Camera</title><style>body{background:#142332;color:white;text-align:center;font:18px sans-serif}
img{width:min(95%,640px)}a{color:#6de}</style><h2>ESPS31-32-DevKit</h2>
<img id="cam" alt="Camera"><p><a href="/capture" download="s31.jpg">Save JPEG</a></p>
<script>const im=document.querySelector('#cam');function next(){im.src='/capture?'+Date.now()}
im.onload=()=>setTimeout(next,100);im.onerror=()=>setTimeout(next,1500);next()</script>)html");
}

static esp_err_t camera() {
    esp_err_t err = init_camera();
    if (err != ESP_OK) return err;
    httpd_handle_t server = nullptr;
    httpd_config_t conf = HTTPD_DEFAULT_CONFIG();
    conf.stack_size = 12288;
    if ((err = httpd_start(&server, &conf)) != ESP_OK) return err;
    httpd_uri_t page{};
    page.method = HTTP_GET;
    page.uri = "/";
    page.handler = preview;
    if ((err = httpd_register_uri_handler(server, &page)) != ESP_OK) return err;
    page.uri = "/capture";
    page.handler = capture;
    return httpd_register_uri_handler(server, &page);
}

extern "C" void app_main() {
    initArduino();
    Serial.begin(921600);
    delay(300);
    Serial.printf("ESPS31-32-DevKit PSRAM: %u bytes\n", unsigned(ESP.getPsramSize()));
    connectWifi();
    esp_err_t err = camera();
    if (err == ESP_OK) Serial.printf("http://%s/\n", WiFi.localIP().toString().c_str());
    else Serial.printf("Camera failed: %s\n", esp_err_to_name(err));
}
