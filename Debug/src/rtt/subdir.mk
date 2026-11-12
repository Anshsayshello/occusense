################################################################################
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
S_UPPER_SRCS += \
../src/rtt/SEGGER_RTT_ASM_ARMv7M.S 

C_SRCS += \
../src/rtt/SEGGER_RTT.c \
../src/rtt/SEGGER_RTT_printf.c 

C_DEPS += \
./src/rtt/SEGGER_RTT.d \
./src/rtt/SEGGER_RTT_printf.d 

OBJS += \
./src/rtt/SEGGER_RTT.o \
./src/rtt/SEGGER_RTT_ASM_ARMv7M.o \
./src/rtt/SEGGER_RTT_printf.o 

SREC += \
occusense_fw.srec 

S_UPPER_DEPS += \
./src/rtt/SEGGER_RTT_ASM_ARMv7M.d 

MAP += \
occusense_fw.map 


# Each subdirectory must supply rules for building sources it contributes
src/rtt/%.o: ../src/rtt/%.c
	$(file > $@.in,-mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 -O2 -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-strict-aliasing -Wunused -Wuninitialized -Wall -Wextra -Wmissing-declarations -Wconversion -Wpointer-arith -Wshadow -Wlogical-op -Waggregate-return -Wfloat-equal -g -D_RENESAS_RA_ -D_RA_CORE=CM33 -D_RA_ORDINAL=1 -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg/bsp" -I"F:/WORK USAGE/e2Studio/occusense_fw/src/rtt" -I"." -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_gen" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/aws" -I"F:/WORK USAGE/e2Studio/occusense_fw/src" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/api" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/instances" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/src/rm_freertos_port" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/aws/FreeRTOS/FreeRTOS/Source/include" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/arm/CMSIS_6/CMSIS/Core/Include" -std=c99 -Wno-stringop-overflow -Wno-format-truncation --param=min-pagesize=0 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" -c -o "$@" -x c "$<")
	@echo Building file: $< && arm-none-eabi-gcc @"$@.in"
src/rtt/%.o: ../src/rtt/%.S
	$(file > $@.in,-mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 -O2 -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-strict-aliasing -Wunused -Wuninitialized -Wall -Wextra -Wmissing-declarations -Wconversion -Wpointer-arith -Wshadow -Wlogical-op -Waggregate-return -Wfloat-equal -g -x assembler-with-cpp -D_RENESAS_RA_ -D_RA_CORE=CM33 -D_RA_ORDINAL=1 -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg/bsp" -I"F:/WORK USAGE/e2Studio/occusense_fw/src/rtt" -I"." -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_gen" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/aws" -I"F:/WORK USAGE/e2Studio/occusense_fw/src" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/api" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/instances" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/src/rm_freertos_port" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/aws/FreeRTOS/FreeRTOS/Source/include" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/arm/CMSIS_6/CMSIS/Core/Include" -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" -c -o "$@" "$<")
	@echo Building file: $< && arm-none-eabi-gcc @"$@.in"

