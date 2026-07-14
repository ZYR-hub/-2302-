// main.c - MSP430电子时钟程序
#include <msp430.h>

// 数据类型定义
typedef unsigned char byte;
typedef unsigned int word;

// 全局变量
volatile struct {
    byte hour;      // 小时 (0-23)
    byte minute;    // 分钟 (0-59)
    byte second;    // 秒 (0-59)
    byte year;      // 年份 (00-99, 表示2000-2099)
    byte month;     // 月份 (1-12)
    byte day;       // 日期 (1-31)
} rtc = {12, 0, 0, 24, 5, 1};  // 默认时间: 2024年5月1日 12:00:00

// 数码管显示相关
volatile byte display_buf[4] = {0, 0, 0, 0};
volatile byte display_index = 0;
volatile byte display_mode = 0;  // 0:显示时间, 1:显示日期
volatile byte blink_flag = 0;    // 闪烁标志

// 按键相关
volatile byte key_state[8] = {0};  // 按键状态
volatile byte key_press[8] = {0};  // 按键按下标志
volatile byte key_release[8] = {0}; // 按键释放标志
volatile byte setting_mode = 0;    // 0:正常, 1:设置时间, 2:设置日期
volatile byte setting_pos = 0;     // 设置位置

// 数码管段选编码 (共阴极，对应P1.0-P1.7: A,B,C,D,E,F,G,DP)
const byte segment_table[11] = {
    // 0     1     2     3     4     5     6     7     8     9     -
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x40
};

// 数码管位选控制 (P2.0-P2.3: 四位数码管位选，P2.0是最高位)
const byte digit_select[4] = {
    0x08,  // 最高位 (P2.3=0, P2.2=1, P2.1=1, P2.0=1)
    0x04,  // 次高位 (P2.3=1, P2.2=0, P2.1=1, P2.0=1)
    0x02,  // 次低位 (P2.3=1, P2.2=1, P2.1=0, P2.0=1)
    0x01   // 最低位 (P2.3=1, P2.2=1, P2.1=1, P2.0=0)
};

// 初始化系统
void init_system(void) {
    // 停止看门狗
    WDTCTL = WDTPW | WDTHOLD;
    
    // 配置系统时钟为1MHz
    DCOCTL = 0;
    BCSCTL1 = CALBC1_1MHZ;
    DCOCTL = CALDCO_1MHZ;
    
    // 配置P1端口为输出(数码管段选)
    P1DIR = 0xFF;
    P1OUT = 0x00;
    
    // 配置P2端口为输出(数码管位选)
    P2DIR |= BIT0 | BIT1 | BIT2 | BIT3;
    P2OUT = 0x00;
    
    // 配置P3端口为输入(按键) - 使用上拉电阻
    P3DIR &= ~(BIT0 | BIT1 | BIT2 | BIT3 | BIT4 | BIT5 | BIT6 | BIT7);
    P3REN |= BIT0 | BIT1 | BIT2 | BIT3 | BIT4 | BIT5 | BIT6 | BIT7;
    P3OUT |= BIT0 | BIT1 | BIT2 | BIT3 | BIT4 | BIT5 | BIT6 | BIT7;
    
    // 配置定时器A0 - 用于1秒定时
    TA0CTL = TASSEL_2 | MC_1 | TACLR;  // SMCLK, 增计数模式, 清除计数器
    TA0CCR0 = 10000;                   // 1MHz时钟，10000次=10ms
    TA0CCTL0 = CCIE;                   // 使能CCR0中断
    
    // 配置定时器A1 - 用于数码管扫描和按键扫描
    TA1CTL = TASSEL_2 | MC_1 | TACLR;  // SMCLK, 增计数模式, 清除计数器
    TA1CCR0 = 100;                     // 1MHz时钟，100次=100us
    TA1CCTL0 = CCIE;                   // 使能CCR0中断
    
    // 开启全局中断
    __enable_interrupt();
}

// 更新时间（每秒调用）
void update_time(void) {
    rtc.second++;
    if (rtc.second >= 60) {
        rtc.second = 0;
        rtc.minute++;
        if (rtc.minute >= 60) {
            rtc.minute = 0;
            rtc.hour++;
            if (rtc.hour >= 24) {
                rtc.hour = 0;
                // 日期更新逻辑
                rtc.day++;
                byte days_in_month;
                switch(rtc.month) {
                    case 1: case 3: case 5: case 7: case 8: case 10: case 12:
                        days_in_month = 31;
                        break;
                    case 4: case 6: case 9: case 11:
                        days_in_month = 30;
                        break;
                    case 2:
                        // 简单闰年判断（能被4整除）
                        days_in_month = ((rtc.year % 4) == 0) ? 29 : 28;
                        break;
                    default:
                        days_in_month = 31;
                }
                if (rtc.day > days_in_month) {
                    rtc.day = 1;
                    rtc.month++;
                    if (rtc.month > 12) {
                        rtc.month = 1;
                        rtc.year++;
                        if (rtc.year >= 100) rtc.year = 0;
                    }
                }
            }
        }
    }
}

// 更新显示缓冲区
void update_display_buf(void) {
    if (display_mode == 0) {  // 显示时间
        display_buf[0] = rtc.hour / 10;
        display_buf[1] = rtc.hour % 10;
        display_buf[2] = rtc.minute / 10;
        display_buf[3] = rtc.minute % 10;
        
        // 在设置模式下闪烁
        if (setting_mode == 1) {
            if (blink_flag) {
                switch(setting_pos) {
                    case 0: display_buf[0] = 10; break;  // 小时十位闪烁
                    case 1: display_buf[1] = 10; break;  // 小时个位闪烁
                    case 2: display_buf[2] = 10; break;  // 分钟十位闪烁
                    case 3: display_buf[3] = 10; break;  // 分钟个位闪烁
                }
            }
        }
    } else {  // 显示日期
        display_buf[0] = rtc.year / 10;
        display_buf[1] = rtc.year % 10;
        display_buf[2] = rtc.month / 10;
        display_buf[3] = rtc.month % 10;
        
        // 在设置模式下闪烁
        if (setting_mode == 2) {
            if (blink_flag) {
                switch(setting_pos) {
                    case 0: display_buf[0] = 10; break;  // 年份十位闪烁
                    case 1: display_buf[1] = 10; break;  // 年份个位闪烁
                    case 2: display_buf[2] = 10; break;  // 月份十位闪烁
                    case 3: display_buf[3] = 10; break;  // 月份个位闪烁
                }
            }
        }
    }
}

// 扫描按键
void scan_keys(void) {
    static byte key_count[8] = {0};
    byte port_val = P3IN;
    
    for (byte i = 0; i < 8; i++) {
        byte key_bit = 1 << i;
        
        if (!(port_val & key_bit)) {  // 按键按下
            if (key_state[i] == 0) {
                key_count[i]++;
                if (key_count[i] > 5) {  // 消抖处理
                    key_state[i] = 1;
                    key_press[i] = 1;
                    key_count[i] = 0;
                }
            }
        } else {  // 按键释放
            if (key_state[i] == 1) {
                key_state[i] = 0;
                key_release[i] = 1;
            }
            key_count[i] = 0;
        }
    }
}

// 处理按键事件
void handle_keys(void) {
    // 按键0: 切换显示模式 (时间/日期)
    if (key_press[0]) {
        key_press[0] = 0;
        if (setting_mode == 0) {  // 仅在正常模式下切换显示
            display_mode = !display_mode;
        }
    }
    
    // 按键1: 进入设置模式
    if (key_press[1]) {
        key_press[1] = 0;
        if (setting_mode == 0) {
            setting_mode = (display_mode == 0) ? 1 : 2;
            setting_pos = 0;
        } else {
            setting_mode = 0;  // 退出设置模式
        }
    }
    
    // 按键2: 切换设置位置 (仅在设置模式下)
    if (key_press[2]) {
        key_press[2] = 0;
        if (setting_mode > 0) {
            setting_pos = (setting_pos + 1) % 4;
        }
    }
    
    // 按键3: 增加数值
    if (key_press[3]) {
        key_press[3] = 0;
        if (setting_mode == 1) {  // 设置时间
            switch(setting_pos) {
                case 0: if (rtc.hour < 23) rtc.hour += 10; break;
                case 1: if (rtc.hour % 10 < 9) rtc.hour++; break;
                case 2: if (rtc.minute < 50) rtc.minute += 10; break;
                case 3: if (rtc.minute % 10 < 9) rtc.minute++; break;
            }
        } else if (setting_mode == 2) {  // 设置日期
            switch(setting_pos) {
                case 0: if (rtc.year < 90) rtc.year += 10; break;
                case 1: if (rtc.year % 10 < 9) rtc.year++; break;
                case 2: if (rtc.month < 10) rtc.month += 10; break;
                case 3: if (rtc.month % 10 < 9) rtc.month++; break;
            }
        }
    }
    
    // 按键4: 减少数值
    if (key_press[4]) {
        key_press[4] = 0;
        if (setting_mode == 1) {  // 设置时间
            switch(setting_pos) {
                case 0: if (rtc.hour >= 10) rtc.hour -= 10; break;
                case 1: if (rtc.hour % 10 > 0) rtc.hour--; break;
                case 2: if (rtc.minute >= 10) rtc.minute -= 10; break;
                case 3: if (rtc.minute % 10 > 0) rtc.minute--; break;
            }
        } else if (setting_mode == 2) {  // 设置日期
            switch(setting_pos) {
                case 0: if (rtc.year >= 10) rtc.year -= 10; break;
                case 1: if (rtc.year % 10 > 0) rtc.year--; break;
                case 2: if (rtc.month > 10) rtc.month -= 10; break;
                case 3: if (rtc.month % 10 > 0) rtc.month--; break;
            }
        }
    }
    
    // 按键5: 复位秒数 (仅在设置时间时)
    if (key_press[5]) {
        key_press[5] = 0;
        if (setting_mode == 1) {
            rtc.second = 0;
        }
    }
    
    // 清除所有按键释放标志
    for (byte i = 0; i < 8; i++) {
        key_release[i] = 0;
    }
}

// 主函数
int main(void) {
    init_system();
    
    // 启动定时器
    TA0CTL |= MC_1;  // 启动定时器A0
    TA1CTL |= MC_1;  // 启动定时器A1
    
    while(1) {
        // 处理按键事件
        handle_keys();
        
        // 更新显示缓冲区
        update_display_buf();
        
        // 进入低功耗模式，等待中断唤醒
        __low_power_mode_0();
    }
    
    return 0;
}

// 定时器A0中断 - 1秒定时和闪烁控制
#pragma vector=TIMER0_A0_VECTOR
__interrupt void Timer_A0_ISR(void) {
    static word ten_ms_counter = 0;
    static word blink_counter = 0;
    
    ten_ms_counter++;
    blink_counter++;
    
    // 每秒更新一次时间
    if (ten_ms_counter >= 100) {  // 100 * 10ms = 1秒
        ten_ms_counter = 0;
        
        // 仅在正常模式下更新时间
        if (setting_mode == 0) {
            update_time();
        }
    }
    
    // 控制闪烁频率 (0.5秒周期)
    if (blink_counter >= 50) {  // 50 * 10ms = 0.5秒
        blink_counter = 0;
        blink_flag = !blink_flag;
    }
    
    // 退出低功耗模式
    __low_power_mode_off_on_exit();
}

// 定时器A1中断 - 数码管扫描和按键扫描
#pragma vector=TIMER1_A0_VECTOR
__interrupt void Timer_A1_ISR(void) {
    static byte scan_counter = 0;
    
    scan_counter++;
    
    // 数码管扫描 (每2次中断扫描一次，约200us * 2 = 400us)
    if (scan_counter >= 2) {
        scan_counter = 0;
        
        // 先关闭所有数码管
        P1OUT = 0x00;
        
        // 设置位选
        P2OUT = digit_select[display_index];
        
        // 设置段选
        P1OUT = segment_table[display_buf[display_index]];
        
        // 更新扫描索引
        display_index = (display_index + 1) % 4;
    }
    
    // 按键扫描 (每20ms扫描一次)
    static word key_scan_counter = 0;
    key_scan_counter++;
    if (key_scan_counter >= 200) {  // 200 * 100us = 20ms
        key_scan_counter = 0;
        scan_keys();
    }
    
    // 退出低功耗模式
    __low_power_mode_off_on_exit();
}

// 延时函数 (毫秒)
void delay_ms(word ms) {
    while(ms--) {
        __delay_cycles(1000);  // 1MHz时钟，1000周期=1ms
    }
}