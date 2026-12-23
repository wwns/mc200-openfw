#include <stdio.h>
#include <string.h>
#include <imp/imp_system.h>
#include <imp/imp_isp.h>
#include <imp/imp_framesource.h>
#include <imp/imp_encoder.h>

int main(void) {
    int ret;
    IMPSensorInfo sinfo;
    memset(&sinfo, 0, sizeof(sinfo));
    strcpy(sinfo.name, "sc2331");
    sinfo.cbus_type = TX_SENSOR_CONTROL_INTERFACE_I2C;
    strcpy(sinfo.i2c.type, "sc2331");
    sinfo.i2c.addr = 0x30;

    printf("1. IMP_ISP_Open...\n");
    ret = IMP_ISP_Open(); printf("   -> %d\n", ret);
    ret = IMP_ISP_AddSensor(&sinfo); printf("2. AddSensor -> %d\n", ret);
    ret = IMP_ISP_EnableSensor(); printf("3. EnableSensor -> %d\n", ret);
    ret = IMP_System_Init(); printf("4. System_Init -> %d\n", ret);

    IMPEncoderCHNAttr attr;
    memset(&attr, 0, sizeof(attr));
    attr.encAttr.enType = PT_H264;
    attr.encAttr.profile = 1;
    attr.encAttr.picWidth = 1920;
    attr.encAttr.picHeight = 1080;
    attr.rcAttr.outFrmRate.frmRateNum = 25;
    attr.rcAttr.outFrmRate.frmRateDen = 1;
    attr.rcAttr.maxGop = 25;
    attr.rcAttr.attrRcMode.rcMode = ENC_RC_MODE_CBR;
    attr.rcAttr.attrRcMode.attrH264Cbr.outBitRate = 2048;
    attr.rcAttr.attrRcMode.attrH264Cbr.maxQp = 42;
    attr.rcAttr.attrRcMode.attrH264Cbr.minQp = 16;
    attr.rcAttr.attrRcMode.attrH264Cbr.iBiasLvl = 0;
    attr.rcAttr.attrRcMode.attrH264Cbr.frmQPStep = 3;
    attr.rcAttr.attrRcMode.attrH264Cbr.gopQPStep = 15;
    attr.rcAttr.attrRcMode.attrH264Cbr.adaptiveMode = false;
    attr.rcAttr.attrRcMode.attrH264Cbr.gopRelation = false;

    ret = IMP_Encoder_CreateGroup(0); printf("5. CreateGroup -> %d\n", ret);
    ret = IMP_Encoder_CreateChn(0, &attr); printf("6. CreateChn(H264 1080p) -> %d\n", ret);
    if (ret == 0) {
        printf("SUCCESS! H264 encoder channel created!\n");
        IMP_Encoder_DestroyChn(0);
    }
    IMP_Encoder_DestroyGroup(0);
    IMP_System_Exit();
    return 0;
}
