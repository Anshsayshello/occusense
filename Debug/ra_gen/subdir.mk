################################################################################
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../ra_gen/common_data.c \
../ra_gen/comms_thread.c \
../ra_gen/control_thread.c \
../ra_gen/energy_thread.c \
../ra_gen/hal_data.c \
../ra_gen/main.c \
../ra_gen/occup_thread.c \
../ra_gen/pin_data.c \
../ra_gen/supervisor_thread.c \
../ra_gen/vector_data.c 

C_DEPS += \
./ra_gen/common_data.d \
./ra_gen/comms_thread.d \
./ra_gen/control_thread.d \
./ra_gen/energy_thread.d \
./ra_gen/hal_data.d \
./ra_gen/main.d \
./ra_gen/occup_thread.d \
./ra_gen/pin_data.d \
./ra_gen/supervisor_thread.d \
./ra_gen/vector_data.d 

OBJS += \
./ra_gen/common_data.o \
./ra_gen/comms_thread.o \
./ra_gen/control_thread.o \
./ra_gen/energy_thread.o \
./ra_gen/hal_data.o \
./ra_gen/main.o \
./ra_gen/occup_thread.o \
./ra_gen/pin_data.o \
./ra_gen/supervisor_thread.o \
./ra_gen/vector_data.o 

SREC += \
occusense_fw.srec 

MAP += \
occusense_fw.map 


# Each subdirectory must supply rules for building sources it contributes
ra_gen/%.o: ../ra_gen/%.c
	$(file > $@.in,-mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 -O2 -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-strict-aliasing -Wunused -Wuninitialized -Wall -Wextra -Wmissing-declarations -Wconversion -Wpointer-arith -Wshadow -Wlogical-op -Waggregate-return -Wfloat-equal -g -D_RENESAS_RA_ -D_RA_CORE=CM33 -D_RA_ORDINAL=1 -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg/bsp" -I"F:/WORK USAGE/e2Studio/occusense_fw/src/rtt" -I"." -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_gen" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/fsp_cfg" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra_cfg/aws" -I"F:/WORK USAGE/e2Studio/occusense_fw/src" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/api" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/inc/instances" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/fsp/src/rm_freertos_port" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/aws/FreeRTOS/FreeRTOS/Source/include" -I"F:/WORK USAGE/e2Studio/occusense_fw/ra/arm/CMSIS_6/CMSIS/Core/Include" -std=c99 -Wno-stringop-overflow -Wno-format-truncation --param=min-pagesize=0 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" -c -o "$@" -x c "$<")
	@echo Building file: $< && arm-none-eabi-gcc @"$@.in"

