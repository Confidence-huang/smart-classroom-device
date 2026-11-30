/* NUCLEO-F413ZH A3 is PC1 / ADC1_IN11 (UM1974 Table 16).
 * ADC1's software-triggered injected rank leaves regular ranks on ADC1_IN3/IN15 intact.
 * Only the environment task may convert. The LCD task takes the latest press.
 */
#include "app_nav.h"
#include "main.h"      /* GPIO and ADC HAL types from the selected STM32 project. */
#include "cmsis_os.h"  /* Protect the single pending key across tasks. */

extern ADC_HandleTypeDef hadc1;
static Nav nav;
static NavKey pending;
static bool ready;

void AppNav_Init(void)
{
    __HAL_RCC_GPIOC_CLK_ENABLE();
    GPIO_InitTypeDef pin = {.Pin = GPIO_PIN_1, .Mode = GPIO_MODE_ANALOG, .Pull = GPIO_NOPULL};
    HAL_GPIO_Init(GPIOC, &pin);

    ADC_InjectionConfTypeDef channel = {
        .InjectedChannel = ADC_CHANNEL_11, .InjectedRank = ADC_INJECTED_RANK_1,
        .InjectedSamplingTime = ADC_SAMPLETIME_144CYCLES, .InjectedNbrOfConversion = 1U,
        .ExternalTrigInjecConv = ADC_INJECTED_SOFTWARE_START,
    };
    ready = HAL_ADCEx_InjectedConfigChannel(&hadc1, &channel) == HAL_OK;
}

void AppNav_Poll(void)
{
    if (!ready) return; /* GPIO/ADC setup failure leaves the dashboard operational. */
    uint16_t raw = UINT16_MAX;
    /* This task calls us only after the regular group has stopped. */
    if (HAL_ADCEx_InjectedStart(&hadc1) == HAL_OK) {
        if (HAL_ADCEx_InjectedPollForConversion(&hadc1, 2U) == HAL_OK) {
            raw = (uint16_t)HAL_ADCEx_InjectedGetValue(&hadc1, ADC_INJECTED_RANK_1);
        }
        (void)HAL_ADCEx_InjectedStop(&hadc1);
    }
    const NavKey event = Nav_Sample(&nav, raw);
    if (event == NAV_NONE) return;
    taskENTER_CRITICAL();
    pending = event; /* Leave only the most recent press if the LCD is busy. */
    taskEXIT_CRITICAL();
}

NavKey AppNav_Take(void)
{
    taskENTER_CRITICAL();
    const NavKey event = pending;
    pending = NAV_NONE;
    taskEXIT_CRITICAL();
    return event;
}
