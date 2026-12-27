Unicode true
RequestExecutionLevel user
Name "AnkiDesk installer lifecycle control"
OutFile "${OUTPUT}"
!include "MUI2.nsh"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"
Section "Control"
!ifdef SHOWCONFIRM
  MessageBox MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION "确认执行独立测试？" IDYES verify
  SetErrorLevel 2
  Abort "取消独立测试"
  verify:
!endif
!ifdef SYSTEMCALL
  System::Call 'kernel32::GetCurrentProcessId() i.r0'
!endif
  DetailPrint "Control only; no files and no registration"
  SetErrorLevel 0
SectionEnd
