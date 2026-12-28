# -*- coding: utf-8 -*-
Unicode true
RequestExecutionLevel user
CRCCheck force
!ifdef TEST_SANDBOX
  SetCompressor zlib
!else
  SetCompressor lzma
!endif
!ifdef DISTRIBUTION_SIGN
  !uninstfinalize '$%ANKIDESK_WINDOWS_UNINSTALL_COMMAND% "%1"' = 0
  !define SIGNING_NOTICE ""
!else
  !define SIGNING_NOTICE "此安装包尚未签名。"
!endif
!include "${BUILD}/version.nsh"
!include "MUI2.nsh"
!include "x64.nsh"
!include "Win\COM.nsh"
!define PRODUCT "AnkiDesk"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\io.github.ankidesk.desktop"
!ifdef TEST_SANDBOX
  ; The integration build has a single compile-time, random test directory.
  ; It has no registry, shortcut, profile or normal install path.
  !define ROOT "$PROFILE\${TEST_SANDBOX}"
  SilentInstall silent
  SilentUnInstall silent
!else
  !define ROOT "$LOCALAPPDATA\Programs"
!endif
!ifdef TEST_SANDBOX
  !define LOGIN_DIR "${ROOT}\test-links"
!else
  !define LOGIN_DIR "$SMSTARTUP"
!endif
!define TARGET "${ROOT}\${PRODUCT}"
!define STAGE "${ROOT}\${PRODUCT}.installing"
Name "${PRODUCT}"
OutFile "${BUILD}/AnkiDeskSetup.exe"
InstallDir "${TARGET}"
VIProductVersion ${SETUP_VERSION}.0
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "FileVersion" "${SETUP_VERSION}"
VIAddVersionKey "FileDescription" "AnkiDesk x64 Setup"
VIAddVersionKey "LegalCopyright" "AnkiDesk"
!define MUI_ICON "AnkiDesk.ico"
!define MUI_UNICON "AnkiDesk.ico"
!define MUI_WELCOMEPAGE_TEXT "${SIGNING_NOTICE}将安装在当前用户的 Programs 目录，不会迁移账号或自动启动。$\r$\n$\r$\n升级或还原前请先退出程序。只有受支持且文件完整的版本可以升级。卸载保留配置；如需清除登录状态，请先在应用中注销。"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!ifndef TEST_SANDBOX
  !define MUI_FINISHPAGE_RUN
  !define MUI_FINISHPAGE_RUN_NOTCHECKED
  !define MUI_FINISHPAGE_RUN_TEXT "安装并启用无人值守系统服务（开机在线、支持锁屏与 UAC 远控，需要管理员权限）"
  !define MUI_FINISHPAGE_RUN_FUNCTION InstallUnattendedService
!endif
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

; Never follow a junction when installing or removing a tree. Do not modify
; a live tree in place, even when /D= is supplied.
!macro CheckDirectory path
  System::Call 'kernel32::GetFileAttributesW(w "${path}") i.r0'
  IntCmp $0 -1 unsafe
  IntOp $0 $0 & 0x410
  IntCmp $0 0x10 +1 unsafe unsafe
!macroend

; Do not partially uninstall a running application. Test the allowlisted
; files for deletability before deleting any of them, ignoring absent files.
!macro CheckFile path
  System::Call 'kernel32::GetFileAttributesW(w "${path}") i.r0'
  IntCmp $0 -1 +7
  IntOp $0 $0 & 0x410
  IntCmp $0 0 +1 unsafe unsafe
  System::Call 'kernel32::CreateFileW(w "${path}", i 0x10000, i 7, p 0, i 3, i 0x200000, p 0) p.r1'
  IntCmp $1 -1 locked
  System::Call 'kernel32::CloseHandle(p r1)'
  Nop
!macroend

!include "transaction.nsh"

Function un.onInit
!ifdef TEST_SANDBOX
  IfFileExists "${ROOT}\.installer-test" +1 denied
!else
  IfSilent denied
!endif
  SetShellVarContext current
  !insertmacro SingleInstaller denied
  StrCmp $INSTDIR "${TARGET}" +1 denied
  SetRegView 64
  Return
  denied:
    SetErrorLevel 2
    Abort
FunctionEnd

; Only remove this installation's own optional login shortcut. Never
; resolve, execute or delete a same-named link with a different target.
Function un.RemoveLoginItem
  StrCpy $5 "${LOGIN_DIR}\${PRODUCT}.lnk"
  System::Call 'kernel32::GetFileAttributesW(w "${LOGIN_DIR}") i.r0'
  IntOp $0 $0 & 0x410
  IntCmp $0 0x10 +1 preserve preserve
  System::Call 'kernel32::GetFileAttributesW(w r5) i.r0'
  IntOp $0 $0 & 0x410
  IntCmp $0 0 +1 preserve preserve
  StrCpy $0 0
  StrCpy $1 0
  StrCpy $6 0
  !insertmacro ComHlpr_CreateInProcInstance ${CLSID_ShellLink} ${IID_IShellLink} r0 ""
  StrCmp $0 0 preserve
  ${IUnknown::QueryInterface} $0 '("${IID_IPersistFile}",.r1).r2'
  StrCmp $2 0 +1 release
  ${IPersistFile::Load} $1 '(r5,0).r2'
  StrCmp $2 0 +1 release
  ${IShellLink::GetPath} $0 '(.r3,${NSIS_MAX_STRLEN},0,4).r2'
  StrCmp $2 0 +1 release
  StrCmp $3 "$INSTDIR\AnkiDesk.exe" +1 release
  ${IShellLink::GetArguments} $0 '(.r3,${NSIS_MAX_STRLEN}).r2'
  StrCmp $2 0 +1 release
  StrCmpS $3 "--login-item" +1 release
  ${IShellLink::GetDescription} $0 '(.r3,${NSIS_MAX_STRLEN}).r2'
  StrCmp $2 0 +1 release
  StrCmpS $3 "AnkiDesk" +1 release
  StrCpy $6 1
  release:
    !insertmacro ComHlpr_SafeRelease $1
    !insertmacro ComHlpr_SafeRelease $0
    StrCmp $6 1 +1 preserve
    ClearErrors
    Delete "$5"
    IfErrors removalFailed
  preserve:
    ClearErrors
    Return
  removalFailed:
    Abort "无法移除登录启动快捷方式。请检查权限后重试。"
FunctionEnd

!ifndef TEST_SANDBOX
Function InstallUnattendedService
  ExecShell "runas" "$INSTDIR\AnkiDesk.exe" "--install-service"
FunctionEnd
!endif

Section "Uninstall"
  !insertmacro CheckDirectory "${ROOT}"
  !insertmacro CheckDirectory "$INSTDIR"
  FileOpen $0 "$INSTDIR\.ankidesk-preview" r
  IfErrors unsafe
  FileRead $0 $1
  FileClose $0
  StrCmp $1 "io.github.ankidesk.desktop/${SETUP_VERSION}" +1 unsafe
!ifndef TEST_SANDBOX
  ; Only ERROR_SERVICE_DOES_NOT_EXIST proves that there is no service.
  ; Failure, denied elevation or a still-registered service must preserve the client.
  StrCpy $3 0
  svc_check:
  System::Call 'advapi32::OpenSCManagerW(p 0, p 0, i 1) p.r0'
  IntCmp $0 0 svc_failed
  System::Call 'advapi32::OpenServiceW(p r0, w "AnkiDeskService", i 4) p.r1 ?e'
  Pop $2
  System::Call 'advapi32::CloseServiceHandle(p r0)'
  IntCmp $1 0 svc_missing
  System::Call 'advapi32::CloseServiceHandle(p r1)'
  StrCmp $3 1 svc_failed
  StrCpy $3 1
  ClearErrors
  ExecShellWait "runas" "$INSTDIR\AnkiDesk.exe" "--uninstall-service" SW_SHOWNORMAL $4
  IfErrors svc_failed
  StrCmp $4 0 svc_check svc_failed
  svc_missing:
  StrCmp $2 1060 svc_check_done
  svc_failed:
  SetErrorLevel 3
  Abort "未能确认无人值守系统服务已移除，已停止卸载。请允许管理员授权并重试。"
  svc_check_done:
!endif
  !insertmacro PrepareGuard
  !include "${BUILD}/uninstall.nsh"
  ; An unrecognized or busy rollback copy must never be removed.
  !insertmacro Inspect previous $PriorImage
  StrCmp $PriorImage ${OLD} +1 keepPrevious
  !insertmacro Discard "${PREVIOUS}"
  keepPrevious:
  ClearErrors
  Delete "$INSTDIR\.ankidesk-preview"
!ifdef TEST_SANDBOX
  Delete "$INSTDIR\.installer-test"
!else
  Delete "$SMPROGRAMS\${PRODUCT}.lnk"
  DeleteRegKey HKCU "${REGKEY}"
!endif
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Goto done
  unsafe:
    Abort "安装路径已改变，未继续删除。"
  locked:
    Abort "有文件正在使用，请退出 AnkiDesk 后重试。"
  done:
SectionEnd
