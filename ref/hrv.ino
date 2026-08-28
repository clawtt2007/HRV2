// 头文件
#include <math.h>;
#include <MsTimer2.h>;
#include <Arduino.h>;
#include <U8g2lib.h>;
#include <U8g2wqy.h>
#include <SPI.h>
#include <SD.h>
#include <Wire.h>
#include <SoftwareSerial.h>
#include <ThreeWire.h>
#include <RtcDS1302.h>

//定义OLED显示器型号
U8G2_SSD1306_128X64_NONAME_1_HW_I2C u8g2(U8G2_R0, /* clock=*/SCL, /* data=*/SDA, /* reset=*/U8X8_PIN_NONE);

//定义SD操作对象
File heartData;

//定义时钟对象
ThreeWire myWire(8, 9, 7);
RtcDS1302<ThreeWire> Rtc(myWire);

//定义管脚
#define green_btn 41
#define red_btn 40
#define red_pin 34
#define blue_pin 35
#define green_pin 36


//新增心率相关变量
float _bpm;    //心率，正常范围是60-100次/分。
float _ibi;    //两个相邻的R波峰（即心电图上的峰值）之间的时间间隔，毫秒
float _sdnn;   //表示所有RR间隔的标准差，用于测量心率变异性的总体波动程度。
float _sdsd;   //表示相邻RR间隔差值的标准差,越大越反映心脏调节能力
float _rmssd;  //表示相邻RR间隔差值平方和的平方根
float _pnn20;  //表示连续心跳间隔变化超过20ms的百分比
float _pnn50;  //表示连续心跳间隔变化超过50ms的百分比

//新增控制变量
boolean readyFlag = false;
int percent;
String result;

// -------------------- User Settable Variables --------------------
int8_t hrpin = 0;         // 传感器连接的模拟引脚
int8_t Verbose = 1;       // 是否报告测量值和描述（1），或仅报告测量值（0）；参见文档。
int8_t report_hr = 0;     // 如果为1，则还报告原始心率和峰值阈值数据，否则设置为0（默认为0）
int8_t thresholding = 1;  // 是否使用阈值法，可能会在高变异性条件下导致错误拒绝
float max_bpm = 180;      // 预期的最大心率，用于错误检测（默认为180）
float min_bpm = 45;       // 预期的最小心率，用于错误检测（默认为45）
bool DEBUG = false;        //调试信息开关


// -------------------- Non-Settable Variables --------------------
// 不要修改
int largestVal = 0;
int largestValPos = 0;
int clippingcount = 0;
int8_t clipFlag = 0;
int clipStart = 0;
int8_t clipEnd = 0;
int lastVal = 0;
int16_t max_RR = (60.0 / min_bpm) * 1000.0;
int16_t min_RR = (60.0 / max_bpm) * 1000.0;
long rrDiff;


// -------------------- 定义数据结构 --------------------
struct workingDataContainer {
  long absoluteCount = 0;

  //buffers 缓冲区变量
  long curVal = 0;
  int16_t datalen = 100;
  int16_t hrData[100] = { 0 };  //100个数据点的数组
  int8_t buffPos = 0;

  //movavg variables移动平均变量
  int16_t windowSize = 60;        //windowSize in samples
  int16_t hrMovAvg[100] = { 0 };  //移动平均
  int8_t oldestValuePos = 1;
  long movAvgSum = 0;
  int16_t rangeLow = 0;
  int16_t rangeLowNext = 1024;
  int16_t rangeHigh = 1023;
  int16_t rangeHighNext = 1;
  int16_t rangeCounter = 0;

  //peak variables 峰值变量
  int16_t ROI[60] = { 0 };
  //int16_t ROI_interp[40] = {0};
  int8_t ROIPos = 0;
  int8_t peakFlag = 0;
  int8_t ROI_overflow = 0;
  long curPeak = 0;
  long curPeakEnd = 0;
  long lastPeak = 0;

  //peak validation variables
  int8_t initFlag = 0;  //use for initialisation
  int16_t lastRR = 0;
  int16_t curRR = 0;
  int16_t recent_RR[20] = { 0 };
  int16_t RRDiff[19] = { 0 };
  long RRSqDiff[19] = { 0 };
  int16_t RR_mean = 0;
  int16_t RR_sum = 0;
  int8_t RR_pos = 0;
  int16_t lower_threshold = 0;
  int16_t upper_threshold = 1;
  float rrMean = 0;

  //output measures
  int16_t nn20;
  int16_t nn50;
  float bpm;
  float ibi;
  float sdnn;
  float sdsd;
  float rmssd;
  float pnn20;
  float pnn50;
};

struct workingDataContainer workingData;

// -------------------- Debugging Helper Functions 用于计算可用RAM的空间大小 --------------------
int freeRam() {
  extern int __heap_start, *__brkval;
  int v;
  return (int)&v - (__brkval == 0 ? (int)&__heap_start : (int)__brkval);
}

// -------------------- Define Helper Functions --------------------
// 这段代码的作用是在给定的数组中查找最大值，并根据剪切现象的情况调整最大值的位置，最后返回一个计算结果。
int findMax(int arr[], int arrLen, struct workingDataContainer &workingData) {
  largestVal = 0;
  largestValPos = 0;
  clippingcount = 0;
  clipFlag = 0;
  clipStart = 0;
  clipEnd = 0;
  lastVal = 0;

  for (int i = 0; i < arrLen; i++) {
    if ((abs(lastVal - arr[i]) <= 5) && (arr[i] > 1020)) {
      if (clipFlag == 0) {
        clipFlag = 1;
        clipStart = i;
      } else {
        clippingcount++;
      }
    } else {
      if (clipFlag == 1) {
        clipEnd = i;
      }
    }

    lastVal = arr[i];

    if (arr[i] > largestVal) {
      largestVal = arr[i];
      largestValPos = i;
    }

    if (clippingcount > 3) {
      largestValPos = clipStart + ((clipEnd - clipStart) / 2);
    }
  }

  return workingData.curPeakEnd - (arrLen - largestValPos);
}

//计算recent_RR数组中元素的平均值，并将结果存储在RR_mean变量中。
void getMeanRR(struct workingDataContainer &workingData) {  //returns the mean of the RR_list array.
  workingData.RR_sum = 0;
  for (int i = 0; i < 20; i++) {
    workingData.RR_sum += workingData.recent_RR[i];
  }
  workingData.RR_mean = workingData.RR_sum / 20;
}

//求标准差
float getStdFloat(int16_t data[], float dataLen) {
  float sqSum = 0.0;
  float diff = 0.0;
  float dataMean = getMeanFloat(data, dataLen);
  for (int i = 0; i < dataLen; i++) {
    diff = data[i] - dataMean;
    sqSum += (diff * diff);
  }
  return sqrt(sqSum / dataLen);
}

//计算数组平均值
float getMeanFloat(int16_t data[], float datalen) {
  float sum = 0;
  for (int i = 0; i < datalen; i++) {
    sum += data[i];
  }
  return (sum / datalen);  //return mean
}

float getMeanFloatl(long data[], float datalen) {
  float sum = 0;
  for (int i = 0; i < datalen; i++) {
    sum += data[i];
  }
  return (sum / datalen);  //return mean
}

long mapl(long x, long in_min, long in_max) {
  return (x - in_min) * 1023 / (in_max - in_min) + 1;
}

//建立数据映射范围
void establish_range(struct workingDataContainer &workingData) {
  if (workingData.rangeCounter <= 200) {
    //update upcoming ranges
    if (workingData.rangeLowNext > workingData.curVal) workingData.rangeLowNext = workingData.curVal;
    if (workingData.rangeHighNext < workingData.curVal) workingData.rangeHighNext = workingData.curVal;
    workingData.rangeCounter++;
  } else {
    //set range, minimum range should be bigger than 50
    //otherwise set to default of (0, 1024)
    if ((workingData.rangeHighNext - workingData.rangeLowNext) > 50) {
      //update range
      workingData.rangeLow = workingData.rangeLowNext;
      workingData.rangeHigh = workingData.rangeHighNext;
      workingData.rangeLowNext = 1024;
      workingData.rangeHighNext = 1;
    } else {
      //reset range to default
      workingData.rangeLow = 0;
      workingData.rangeHigh = 1024;
    }
    workingData.rangeCounter = 0;
  }

}

// -------------------- Define Main Functions --------------------
//读取传感器数据
void readSensors(struct workingDataContainer &workingData) {
  workingData.curVal = analogRead(A0);  //read latest sensor value

  establish_range(workingData);                                                                //建立映射范围
  workingData.curVal = mapl(workingData.curVal, workingData.rangeLow, workingData.rangeHigh);  //映射矫正数据
  if (workingData.curVal < 0) workingData.curVal = 0;
  if (workingData.curVal > 1023) workingData.curVal = 1023;

  if (DEBUG) {
    Serial.print("curVal:");
    Serial.println(workingData.curVal);
  }

  workingData.movAvgSum += workingData.curVal;                                                 //update total sum by adding recent value
  workingData.movAvgSum -= workingData.hrData[workingData.oldestValuePos];                     //as well as subtracting oldest value
  workingData.hrMovAvg[workingData.buffPos] = workingData.movAvgSum / workingData.windowSize;  //compute moving average
  workingData.hrData[workingData.buffPos] = workingData.curVal;                                //store sensor value
}
//检查是否是峰值
void checkForPeak(struct workingDataContainer &workingData) {
  if (workingData.hrData[workingData.buffPos] >= workingData.hrMovAvg[workingData.buffPos]) {
    if (workingData.ROIPos >= 60) {
      workingData.ROI_overflow = 1;
      if (report_hr) Serial.print(",");
      return;
    } else {
      workingData.peakFlag = 1;
      workingData.ROI[workingData.ROIPos] = workingData.curVal;
      workingData.ROIPos++;
      workingData.ROI_overflow = 0;
      if (report_hr) Serial.print(",");
      if (DEBUG) Serial.print("检测到一个值");
      return;
    }
  }

  if ((workingData.hrData[workingData.buffPos] <= workingData.hrMovAvg[workingData.buffPos])
      && (workingData.peakFlag == 1)) {
    if (workingData.ROI_overflow == 1) {
      workingData.ROI_overflow = 0;
    } else {
      //solve for peak
      workingData.lastRR = workingData.curRR;
      workingData.curPeakEnd = workingData.absoluteCount;
      workingData.lastPeak = workingData.curPeak;
      workingData.curPeak = findMax(workingData.ROI, workingData.ROIPos, workingData);
      workingData.curRR = (workingData.curPeak - workingData.lastPeak) * 10;
      //Serial.println(workingData.curPeak);
      //add peak to struct
    }
    workingData.peakFlag = 0;
    workingData.ROIPos = 0;

    if (DEBUG) Serial.println(" 开始处理峰值数据:");
    //error detection run, timed at ????????????????????

    if (workingData.curRR > max_RR || workingData.curRR < min_RR) {
      if (report_hr) Serial.print(",");
      return;  //break if outside of BPM bounds anyway
    } else if (workingData.initFlag != 0) {
      if (DEBUG) Serial.println(" 开始确认峰值");
      validatePeak(workingData);
    } else {
      if (DEBUG) Serial.println(" 更新峰值");
      updatePeak(workingData);
    }
  } else if (report_hr) Serial.print(",");
}

//确认峰值
void validatePeak(struct workingDataContainer &workingData) {
  //validate peaks by thresholding, only update if within thresholded band
  if (workingData.initFlag != 0) {
    getMeanRR(workingData);
    if ((workingData.RR_mean * 0.3) <= 300) {
      workingData.lower_threshold = workingData.RR_mean - 300;
      workingData.upper_threshold = workingData.RR_mean + 300;
    } else {
      workingData.lower_threshold = workingData.RR_mean - (0.3 * workingData.RR_mean);
      workingData.upper_threshold = workingData.RR_mean + (0.3 * workingData.RR_mean);
    }

    if (thresholding != 0) {
      if (workingData.curRR < workingData.upper_threshold && workingData.curRR > workingData.lower_threshold)  // &&
      //abs(workingData.curRR - workingData.lastRR) < 500)
      {
        updatePeak(workingData);
      } else {
        if (report_hr) Serial.print(",");
      }
    } else {  //if (abs(workingData.curRR - workingData.lastRR) < 500) {
      updatePeak(workingData);
    }  //else {
    //if(report_hr) Serial.print(",");
    //}
  }
}

//更新峰值
void updatePeak(struct workingDataContainer &workingData) {
  //updates peak positions, adds RR-interval to recent intervals
  workingData.recent_RR[workingData.RR_pos] = workingData.curRR;
  workingData.RR_pos++;
  if (DEBUG) {
    Serial.print("workingData.RR_pos: ");
    Serial.println(workingData.RR_pos);
  }
  //提示信息(共20个）
  Serial.print("已经添加第 ");
  Serial.print(workingData.RR_pos);
  Serial.println(" 个峰值");


  if (workingData.RR_pos >= 20) {
    workingData.RR_pos = 0;
    workingData.initFlag = 1;
    Serial.println("initFlag = 1");

    // 添加提示代码
    Serial.println("数据准备完成，开始计算HRV指标");
  }

  calcMeasures(workingData);  //计算数据

  if (!report_hr) {
    Serial.print("curRR:");
    Serial.print(workingData.curRR);
    Serial.print(", curPeak:");
    Serial.println(workingData.curPeak);
  } else {
    Serial.print(workingData.curRR);
    Serial.print(",");
    Serial.print(workingData.curPeak);
  }
}

void calcRRMeasures(struct workingDataContainer &workingData) {
  //function to calculate RR differences and squared differences
  for (int i = 0; i < 20; i++) {
    int8_t pointer = workingData.RR_pos + i;
    int8_t pointerNext = workingData.RR_pos + i + 1;

    if (pointer >= 20) pointer = pointer - 20;
    if (pointerNext >= 20) pointerNext = pointerNext - 20;

    rrDiff = abs(workingData.recent_RR[pointerNext] - workingData.recent_RR[pointer]);
    workingData.RRDiff[i] = rrDiff;
    workingData.RRSqDiff[i] = rrDiff * rrDiff;
  }
}

void calcMeasures(struct workingDataContainer &workingData) {
  //function to calculate all time series measurements and output results
  //triggered after each n accepted peaks
  calcRRMeasures(workingData);

  workingData.rrMean = getMeanFloat(workingData.recent_RR, 20);
  workingData.nn20 = 0;
  workingData.nn50 = 0;

  for (int i = 0; i < 19; i++) {
    if (workingData.RRDiff[i] >= 20) workingData.nn20++;
    if (workingData.RRDiff[i] >= 50) workingData.nn50++;
  }

  workingData.bpm = 60000.0 / workingData.rrMean;
  workingData.ibi = workingData.rrMean;
  workingData.sdnn = getStdFloat(workingData.recent_RR, 20);
  workingData.sdsd = getStdFloat(workingData.RRDiff, 19);
  workingData.rmssd = pow((getMeanFloatl(workingData.RRSqDiff, 19)), 0.5);
  workingData.pnn20 = float(workingData.nn20) / 20.0;
  workingData.pnn50 = float(workingData.nn50) / 20.0;

  if (workingData.initFlag == 1) {
    readyFlag = true;  //准备状态设置为true,表示数据准备完成

    if (Verbose) {

      //输出时间
      RtcDateTime now = Rtc.GetDateTime();
      String timeStr = getDateTimeString(now);
      Serial.println(timeStr);

      Green();  //指示灯变成绿色

      //取值
      _bpm = workingData.bpm;
      _ibi = workingData.ibi;
      _sdnn = workingData.sdnn;
      _sdsd = workingData.sdsd;
      _rmssd = workingData.rmssd;
      _pnn20 = workingData.pnn20;
      _pnn50 = workingData.pnn50;

      //存入SD卡
      saveToSD();

      //发送至蓝牙
      sendToBT();

      //输出
      Serial.print("bpm: ");
      Serial.println(workingData.bpm);
      Serial.print("ibi: ");
      Serial.println(workingData.ibi);
      Serial.print("sdnn: ");
      Serial.println(workingData.sdnn);
      Serial.print("sdsd: ");
      Serial.println(workingData.sdsd);
      Serial.print("rmssd: ");
      Serial.println(workingData.rmssd);
      Serial.print("pnn20: ");
      Serial.println(workingData.pnn20);
      Serial.print("pnn50: ");
      Serial.println(workingData.pnn50);
    } else {
      Serial.print(workingData.bpm);
      Serial.print(",");
      Serial.print(workingData.ibi);
      Serial.print(",");
      Serial.print(workingData.sdnn);
      Serial.print(",");
      Serial.print(workingData.sdsd);
      Serial.print(",");
      Serial.print(workingData.rmssd);
      Serial.print(",");
      Serial.print(workingData.pnn20);
      Serial.print(",");
      Serial.print(workingData.pnn50);
      Serial.print(",");
    }
  }
}

//中断函数 10ms/次, 100Hz
void getHeartData() {

  //读取传感器的值
  readSensors(workingData);

  //检查是否有峰值数据
  checkForPeak(workingData);

  //输出原始数据
  if (report_hr) {
    Serial.print("hrMovAvg:");
    Serial.print(workingData.hrMovAvg[workingData.buffPos]);
    Serial.print(",curVal:");
    Serial.println(workingData.curVal);
  }

  //update buffer position pointers更新缓存
  workingData.buffPos++;
  workingData.oldestValuePos++;

  //reset buffer pointers if at end of buffer
  if (workingData.buffPos >= 100) workingData.buffPos = 0;
  if (workingData.oldestValuePos >= 100) workingData.oldestValuePos = 0;

  //increment total sample counter (used for RR determination)
  workingData.absoluteCount++;
}

//日期字符串处理函数
#define countof(a) (sizeof(a) / sizeof(a[0]))
String getDateTimeString(const RtcDateTime &dt) {
  char datestring[26];

  snprintf_P(datestring,
             countof(datestring),
             PSTR("%02u/%02u/%04u %02u:%02u:%02u"),
             dt.Month(),
             dt.Day(),
             dt.Year(),
             dt.Hour(),
             dt.Minute(),
             dt.Second());
  //Serial.print(datestring);
  return datestring;
}

//获取文件名，由日期组成20231012.txt
String getFileName() {
  RtcDateTime now = Rtc.GetDateTime();
  char datestring[26];
  snprintf_P(datestring,
             sizeof(datestring),
             PSTR("%04u%02u%02u"),
             now.Year(),
             now.Month(),
             now.Day());

  return String(datestring) + String(".txt");
  //return String(now.Year()) + String(now.Month()) + String(now.Day());
}

//数据存储到SD卡
void saveToSD() {
  //数据存储,SD必须用FAT模式，文件名的长度 <=8
  String fileName = getFileName();
  heartData = SD.open(fileName, FILE_WRITE);

  if (heartData) {
    Serial.print(F("写入SD..."));
    RtcDateTime now = Rtc.GetDateTime();
    String timeStr = getDateTimeString(now);
    String content = String(timeStr) + String(",") + String(_bpm) + String(",") + String(_ibi) + String(",") + String(_sdnn) + String(",") + String(_sdsd) + String(",") + String(_rmssd) + String(",") + String(_pnn20) + String(",") + String(_pnn50);

    heartData.println(content);
    heartData.close();
    Serial.println("写入完成.");
  } else {
    Serial.println(F("写入文件错误"));
  }

  //读取SD文件内容，用于检测写入正确性

  //  heartData = SD.open(fileName);
  //  if (heartData) {
  //    Serial.println("文件内容:");
  //    while (heartData.available()) {
  //      Serial.write(heartData.read());
  //    }
  //    heartData.close();
  //  } else {
  //    Serial.println(F("读取发生错误"));
  //  }
}

//发送到蓝牙
void sendToBT() {
  Serial.print(F("发送至蓝牙..."));
  RtcDateTime now = Rtc.GetDateTime();
  String timeStr = getDateTimeString(now);
  String content = String(timeStr) + String(",") + String(_bpm) + String(",") + String(_ibi) + String(",") + String(_sdnn) + String(",") + String(_sdsd) + String(",") + String(_rmssd) + String(",") + String(_pnn20) + String(",") + String(_pnn50);

  Serial2.println(content);  //通过Serial2发送至蓝牙
  Serial.println(F("发送蓝牙完成..."));
}


//欢迎屏幕
void welcomePage() {
  u8g2.firstPage();
  do {
    u8g2.setFont(myfonts_13pt);
    u8g2.setFontDirection(0);
    u8g2.setFontPosTop();  //这句话必须有，否则汉字显示会出现上下段脱开的情况
    u8g2.setCursor(15, 20);
    u8g2.print("心脏健康小助手");   // 输出不稳定
    u8g2.drawLine(5, 35, 120, 35);  //划线
    u8g2.drawLine(5, 37, 120, 37);
    u8g2.setFont(myfonts_9pt);  //小字体9pt
    u8g2.setCursor(50, 39);     //版本信息
    u8g2.print("V1.0");
    u8g2.setCursor(10, 52);  //版本信息
    u8g2.print("按 <绿色> 按钮开始");

    //    u8g2.setCursor(0, 50);
    //    u8g2.drawUTF8(5, 60, "心健康助手"); //输出稳定  智能心脏健康助手
    //    u8g2.setCursor(60, 40);
    //    u8g2.setFont(u8g2_font_profont29_tn);    //大数字字体
    //    u8g2.print("86");

  } while (u8g2.nextPage());
}

//使用导引
void guide() {
  u8g2.firstPage();
  do {
    u8g2.setFont(myfonts_9pt);
    u8g2.setFontDirection(0);
    u8g2.setFontPosTop();  //这句话必须有，否则汉字显示会出现上下段脱开的情况
    u8g2.setCursor(50, 2);
    u8g2.print("提醒");  // 输出不稳定

    u8g2.setCursor(5, 20);
    u8g2.print("<红灯>亮起时,请把食指");
    u8g2.setCursor(5, 35);
    u8g2.print("放入心率采集器中,保持");
    u8g2.setCursor(5, 50);
    u8g2.print("稳定,直至<绿灯>亮起");

    //    u8g2.drawUTF8(5, 60, "心健康助手"); //输出稳定  智能心脏健康助手
    //    u8g2.setFont(u8g2_font_profont29_tn);    //大数字字体

  } while (u8g2.nextPage());
}
// u8g2.setFont(u8g2_font_profont29_tf); // 大字体，用于显示心率数据



//显示测量结果页面
void mainPage(int percent, String result) {

  u8g2.firstPage();
  do {
    u8g2.setCursor(25, 1);
    u8g2.print("低");
    u8g2.setCursor(60, 1);
    u8g2.print("中");
    u8g2.setCursor(95, 1);
    u8g2.print("高");

    //绘制数据
    u8g2.drawFrame(1, 16, 120, 10);
    u8g2.drawBox(2, 17, int(1.2 * percent), 8);

    //显示关键数据
    u8g2.setCursor(5, 30);
    u8g2.print("当前心率: " + String(_bpm) + String(" b/m"));
    u8g2.setCursor(5, 42);
    u8g2.print("心率波动: " + String(_sdnn) + String(" ms"));  //心率变异性总体波动程度 SDNN - Standard Deviation of NN intervals
    //平均值：50毫秒，范围：32–93毫秒
    u8g2.setCursor(5, 54);
    u8g2.print("评估结果: " + String(result));

  } while (u8g2.nextPage());
}


//  _bpm;  //心率，正常范围是60-100次/分。
//  _ibi;  //两个相邻的R波峰（即心电图上的峰值）之间的时间间隔，毫秒
// _sdnn;  //表示所有RR间隔的标准差，用于测量心率变异性的总体波动程度。
// _sdsd;  //表示相邻RR间隔差值的标准差,越大越反映心脏调节能力
// _rmssd; //表示相邻RR间隔差值平方和的平方根
// _pnn20; //表示连续心跳间隔变化超过20ms的百分比
// _pnn50; //表示连续心跳间隔变化超过50ms的百分比



// 显示函数
void index_page() {
  u8g2.setFont(myfonts_9pt);
  u8g2.setFontPosTop();
  u8g2.setCursor(0, 0);
  u8g2.print("健康");

  u8g2.setCursor(0, 40);
  u8g2.print(String("Rate:") + String(_bpm));
}


//定义LED色彩
void Black() {
  digitalWrite(red_pin, HIGH);
  digitalWrite(blue_pin, HIGH);
  digitalWrite(green_pin, HIGH);
}

void Red() {
  digitalWrite(red_pin, LOW);
  digitalWrite(blue_pin, HIGH);
  digitalWrite(green_pin, HIGH);
}

void Green() {
  digitalWrite(red_pin, HIGH);
  digitalWrite(blue_pin, HIGH);
  digitalWrite(green_pin, LOW);
}

void Blue() {
  digitalWrite(red_pin, HIGH);
  digitalWrite(blue_pin, LOW);
  digitalWrite(green_pin, HIGH);
}

void Yellow() {
  digitalWrite(red_pin, LOW);
  digitalWrite(blue_pin, HIGH);
  digitalWrite(green_pin, LOW);
}


// -------------------- Setup --------------------
void setup() {
  //设置串口
  Serial.begin(250000);
  Serial.println("系统启动...");
  Serial2.begin(9600);

  //设置中断，用于测量心率
  MsTimer2::set(10, getHeartData);
  //MsTimer2::start();
  //MsTimer2::stop();

  //显示器设置
  u8g2.begin();
  u8g2.enableUTF8Print();      // 支持中文输出
  u8g2.setFont(myfonts_13pt);  // 设置中文字体
  u8g2.setFontDirection(0);    // 设置文字方向
  u8g2.setFontPosTop();        // 设置对齐方式(上对齐), 这句话必须有，否则汉字会出现上下段脱开的情况

  //SD初始化 CS端口-> 53   MOSI->51   MISO->50   CLK->52
  if (!SD.begin(53)) {
    Serial.println("SD 初始化失败");
    while (1)
      ;
  }
  Serial.println("SD初始化成功");


  //时钟设置
  Rtc.Begin();
  Rtc.SetIsRunning(true);

  //定义端口的工作模式
  pinMode(green_btn, INPUT);
  pinMode(red_btn, INPUT);
  pinMode(red_pin, OUTPUT);
  pinMode(blue_pin, OUTPUT);
  pinMode(green_pin, OUTPUT);

  //关闭LED灯
  Yellow();

  RtcDateTime now = Rtc.GetDateTime();
  String timeStr = getDateTimeString(now);
  Serial.println(timeStr);

  //显示欢迎界面
  welcomePage();
  delay(3000);

  //按绿色按钮开始
  guide();
  while (!digitalRead(green_btn)) {
    Serial.print(".");
    delay(1000);
  }
}

// -------------------- Main Loop --------------------
void loop() {

  //按绿色按钮启动测量，亮红灯
  if (digitalRead(green_btn)) {
    delay(300);
    if (digitalRead(green_btn)) {
      MsTimer2::start();
      Serial.println("启动时间中断");
      if (readyFlag) {
        Green();
      } else {
        Red();
      }
    }
  }

  //按红色按钮暂停测量，亮绿灯
  if (digitalRead(red_btn)) {
    delay(300);
    if (digitalRead(red_btn)) {
      MsTimer2::stop();
      Serial.println("关闭时间中断");
      Yellow();
    }
  }

  //数据准备到位
  if (readyFlag) {
    Serial.println("OLED显示结果");

    //计算测量结果
    if (_sdnn > 100) {
      percent = 100;
      result = "良好";
    } else if (_sdnn > 80) {
      percent = int(_sdnn);
      result = "良好";
    } else if (_sdnn > 50) {
      percent = int(_sdnn);
      result = "良好";
    } else if (_sdnn > 30) {
      percent = int(_sdnn);
      result = "及时休息";
    } else {
      if (_sdnn <= 0) _sdnn = 0;
      percent = int(_sdnn);
      result = "存在风险";
    }
    //调用显示模块
    mainPage(percent, result);

    
  }


  if (Serial.available() > 0) {
    Serial2.println(Serial.readString());
  }
  if (Serial2.available() > 0) {
    Serial.println(Serial2.readString());
  }

  //  RtcDateTime now = Rtc.GetDateTime();
  //  String timeStr = getDateTimeString(now);
  //  Serial.println(timeStr);

  delay(200);
}
