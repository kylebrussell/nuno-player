/* The dock's firmware: the board's hands and eyes for core/session.c. */

#include "flash_update.h"
#include "front.h"
#include "pins.h"
#include "session.h"
#include "usb_ports.h"

#include "nuno/board_config.h"

#include "FreeRTOS.h"
#include "task.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define DRIVE_OFF_MS      1500u
#define DRIVE_MISSING_MS  15000u  /* from power to being seen on USB, at the most */
#define APPROVE_MS        30000u

/* --- Notes on the debug pad (115200 baud) ----------------------------- */

static void start_notes(void) {
    __HAL_RCC_USART2_CLK_ENABLE();
    Pin_Setup(PIN_DBG_TX, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, GPIO_AF7_USART2);
    USART2->BRR = (HAL_RCC_GetPCLK1Freq() + 57600u) / 115200u;
    USART2->CR1 = USART_CR1_TE | USART_CR1_UE;
}

int _write(int fd, const char *data, int length) {
    (void)fd;
    for (int i = 0; i < length; i++) {
        while (!(USART2->ISR & USART_ISR_TXE_TXFNF)) {
        }
        USART2->TDR = (uint8_t)data[i];
    }
    return length;
}

/* --- What the C library asks of a computer, none of it used ----------- */

int _close(int fd) { (void)fd; errno = EBADF; return -1; }
int _read(int fd, char *data, int length) { (void)fd, (void)data, (void)length; return 0; }
off_t _lseek(int fd, off_t offset, int whence) { (void)fd, (void)offset, (void)whence; return 0; }
int _fstat(int fd, struct stat *info) { (void)fd; info->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _getpid(void) { return 1; }
int _kill(int pid, int signal) { (void)pid, (void)signal; errno = EINVAL; return -1; }
void _exit(int status) { (void)status; Board_Fault(); }

/* --- What the session needs ------------------------------------------- */

static uint32_t s_drive_asked; /* when the drive was last switched on, or the hub restarted */
static unsigned s_hub_restarts;

static uint32_t host_now(void *context) {
    (void)context;
    return xTaskGetTickCount();
}

static void host_wait(void *context, uint32_t ms) {
    (void)context;
    Front_Alive();
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static DockButton host_button(void *context) {
    (void)context;
    return Front_Button();
}

static void host_show(void *context, const DockView *view) {
    static const char *const names[] = { "resting", "loading", "needs a player", "copying", "repairing", "done", "failed" };
    static DockMood last = MOOD_RESTING;
    (void)context;
    if (view->mood != last) {
        last = view->mood;
        printf("%lu %s%s%s\r\n", (unsigned long)xTaskGetTickCount(), names[view->mood], view->player ? ", player" : "",
               view->weak_power ? ", weak power" : "");
    }
    Front_Show(view);
}

static void host_restart_cd(void *context) {
    (void)context;
    printf("%lu drive restarts\r\n", (unsigned long)xTaskGetTickCount());
    Front_DrivePower(false);
    host_wait(NULL, DRIVE_OFF_MS);
    Front_DrivePower(true);
    s_drive_asked = xTaskGetTickCount();
}

static MmcDrive *host_cd_drive(void *context) {
    (void)context;
    MmcDrive *drive = UsbPorts_CdDrive();
    if (drive) {
        s_hub_restarts = 0u;
        s_drive_asked = xTaskGetTickCount();
    } else if (Front_DrivePowered() && s_hub_restarts < 3u && xTaskGetTickCount() - s_drive_asked > DRIVE_MISSING_MS) {
        s_hub_restarts++; /* no use going on for ever: it may not even be plugged in */
        UsbPorts_Restart();
        host_restart_cd(NULL);
    }
    return drive;
}

static bool host_player_here(void *context) { (void)context; return Front_PlayerHere(); }
static void host_player_power(void *context, bool on) { (void)context; Front_PlayerPower(on); }
static void host_player_fast_charge(void *context, bool on) { (void)context; Front_PlayerFastCharge(on); }
static CardDrive *host_card(void *context) { (void)context; return UsbPorts_Card(); }
static bool host_weak_power(void *context) { (void)context; return Front_WeakPower(); }
static void host_update(void *context, const DockFiles *files) { (void)context; FlashUpdate_Look(files); }

static void dock_task(void *parameters) {
    static const DockHost host = {
        .now_ms = host_now, .wait = host_wait, .button = host_button, .show = host_show,
        .cd_drive = host_cd_drive, .restart_cd_drive = host_restart_cd,
        .player_here = host_player_here, .player_power = host_player_power,
        .player_fast_charge = host_player_fast_charge, .card = host_card,
        .weak_power = host_weak_power, .update = host_update,
    };
    static uint32_t seen[READER_WINDOW];
    static DockSession session;
    (void)parameters;
    bool approved = false;

    Front_DrivePower(true);
    s_drive_asked = xTaskGetTickCount();
    Dock_Init(&session, &host, seen);
    for (;;) {
        Dock_Step(&session);
        if (!approved && xTaskGetTickCount() > APPROVE_MS) {
            approved = true;
            FlashUpdate_Approve();
        }
    }
}

int main(void) {
    static StaticTask_t task;
    static StackType_t stack[4096];

    HAL_Init();
    FlashUpdate_CheckTrial();
    Board_ClockInit();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    start_notes();
    printf("\r\nNuno Disc Ripper, built " __DATE__ "\r\n");
    if (!Front_Start() || !UsbPorts_Start() ||
        !xTaskCreateStatic(dock_task, "dock", 4096u, NULL, 1u, stack, &task)) {
        Board_Fault();
    }
    vTaskStartScheduler();
    Board_Fault();
}

/* --- FreeRTOS --------------------------------------------------------- */

void vApplicationIdleHook(void) { __WFI(); }
void vApplicationMallocFailedHook(void) { Board_Fault(); }
void vApplicationStackOverflowHook(TaskHandle_t task, char *name) { (void)task, (void)name; Board_Fault(); }
