################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Application/User/Core/Inc/bridge.c \
../Application/User/Core/Inc/sx1272.c 

OBJS += \
./Application/User/Core/Inc/bridge.o \
./Application/User/Core/Inc/sx1272.o 

C_DEPS += \
./Application/User/Core/Inc/bridge.d \
./Application/User/Core/Inc/sx1272.d 


# Each subdirectory must supply rules for building sources it contributes
Application/User/Core/Inc/%.o Application/User/Core/Inc/%.su Application/User/Core/Inc/%.cyclo: ../Application/User/Core/Inc/%.c Application/User/Core/Inc/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m0plus -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32L073xx -c -I../../Core/Inc -I../../Drivers/STM32L0xx_HAL_Driver/Inc -I../../Drivers/STM32L0xx_HAL_Driver/Inc/Legacy -I../../Drivers/CMSIS/Device/ST/STM32L0xx/Include -I../../Drivers/CMSIS/Include -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -ftls-model=local-exec -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfloat-abi=soft -mthumb -o "$@"

clean: clean-Application-2f-User-2f-Core-2f-Inc

clean-Application-2f-User-2f-Core-2f-Inc:
	-$(RM) ./Application/User/Core/Inc/bridge.cyclo ./Application/User/Core/Inc/bridge.d ./Application/User/Core/Inc/bridge.o ./Application/User/Core/Inc/bridge.su ./Application/User/Core/Inc/sx1272.cyclo ./Application/User/Core/Inc/sx1272.d ./Application/User/Core/Inc/sx1272.o ./Application/User/Core/Inc/sx1272.su

.PHONY: clean-Application-2f-User-2f-Core-2f-Inc

