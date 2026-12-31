#include <assert.h>
#include <string.h>
#include "../examples/json_panel/main/reading.h"
#include "../examples/qr_display/main/vendor/qrcodegen.h"

int main(void)
{
    int value = -1;
    assert(parse_reading("{\"value\":0}", &value) && value == 0);
    assert(parse_reading("{\"value\":100}", &value) && value == 100);
    const char *bad[] = {"", "[]", "{\"value\":null}", "{\"value\":-1}",
                         "{\"value\":101}", "{\"value\":0.2}", "{\"value\":42}abc",
                         "{\"value\":\"10\"}"};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        assert(!parse_reading(bad[i], &value) && value == 100);

    uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], qr[sizeof(tmp)];
    assert(qrcodegen_encodeText("https://github.com/doit-open-org/ESPS31-32", tmp, qr,
                                qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
    assert(qrcodegen_getSize(qr) <= 57 && qrcodegen_getModule(qr, 0, 0));
    char large[1024];
    memset(large, 'z', sizeof(large) - 1);
    large[sizeof(large) - 1] = 0;
    assert(!qrcodegen_encodeText(large, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
    return 0;
}
