@echo off
REM MOCK native bot client for offline Start-RemasterBot NativeExe tests (Windows).
setlocal EnableExtensions
if "%MOCK_NATIVE_EXE_DUMP%"=="" (
  echo mock-native-exe-client.cmd requires MOCK_NATIVE_EXE_DUMP 1>&2
  exit /b 2
)
set "DUMP=%MOCK_NATIVE_EXE_DUMP%"
set "RUN_EXIT=0"
if defined MOCK_NATIVE_EXE_EXIT_CODE set "RUN_EXIT=%MOCK_NATIVE_EXE_EXIT_CODE%"
set "RUN_NUM=1"
if defined MOCK_NATIVE_EXE_APPEND if exist "%DUMP%" (
  for /f %%C in ('findstr /r /c:"^Run=" "%DUMP%" ^| find /c /v ""') do set "RUN_NUM=%%C"
  set /a RUN_NUM+=1
)
>>"%DUMP%" echo Run=%RUN_NUM%
>>"%DUMP%" echo Args=%*
>>"%DUMP%" echo Cwd=%CD%
>>"%DUMP%" echo ---
echo MOCK NativeExe OK Run=%RUN_NUM% exit=%RUN_EXIT%
exit /b %RUN_EXIT%
