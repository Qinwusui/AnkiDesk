; Only these three same-volume locations can participate in a transaction.
; The guard is read-only. It checks every file and directory, both executable
; images, the pinned manifest and the installation marker before a rename.
!define PREVIOUS "${ROOT}\${PRODUCT}${PRIOR_SUFFIX}"
!define OLD 20
!define NEW 21
!define ABSENT 22
Var LiveImage
Var PendingImage
Var PriorImage
Var Operation
Var SetupMutex
!ifdef TEST_SANDBOX
  Var Scenario
!endif

!macro SingleInstaller denied
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Local\AnkiDeskPreviewSetup-152cfa95") p.r0 ?e'
  Pop $1
  StrCpy $SetupMutex $0
  StrCmp $SetupMutex 0 ${denied}
  StrCmp $1 183 ${denied}
!macroend

!macro PrepareGuard
  InitPluginsDir
  ClearErrors
  File "/oname=$PLUGINSDIR\AnkiDeskSetupGuard.exe" "${BUILD}/AnkiDeskSetupGuard.exe"
  IfErrors unsafe
!macroend

!macro Inspect slot result
  ClearErrors
  StrCpy ${result} 0
  ExecWait '"$PLUGINSDIR\AnkiDeskSetupGuard.exe" "${ROOT}" ${slot}' ${result}
  IfErrors 0 +2
  StrCpy ${result} 0
!macroend

!macro RequireImage slot expected fail
  !insertmacro Inspect ${slot} $R6
  StrCmp $R6 ${expected} +1 ${fail}
!macroend

; Only discard a previously verified inactive image. No recursive deletes.
!macro Discard path
  StrCpy $R7 "${path}"
  ClearErrors
  !include "${BUILD}/discard.nsh"
!macroend

Function .onInit
!ifdef TEST_SANDBOX
  IfFileExists "${ROOT}\.installer-test" +1 denied
!else
  IfSilent denied
!endif
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "需要可运行 x64 程序的 Windows 系统。"
    Goto denied
  ${EndIf}
  SetShellVarContext current
  SetRegView 64
  !insertmacro SingleInstaller denied
  StrCpy $INSTDIR "${TARGET}"
  Return
  denied:
    SetErrorLevel 2
    Abort
FunctionEnd

Section "Native preview"
!ifndef TEST_SANDBOX
  CreateDirectory "${ROOT}"
!endif
  !insertmacro CheckDirectory "${ROOT}"
  !insertmacro PrepareGuard
  WriteUninstaller "$PLUGINSDIR\Uninstall.exe"
  IfErrors unsafe
  !insertmacro Inspect live $LiveImage
  !insertmacro Inspect stage $PendingImage
  !insertmacro Inspect previous $PriorImage
  StrCmp $LiveImage ${ABSENT} missing
  StrCmp $LiveImage ${OLD} update
  StrCmp $LiveImage ${NEW} revert unsafe

  missing:
    StrCmp $PriorImage ${OLD} recover
    StrCmp $PriorImage ${ABSENT} +1 unsafe
    StrCmp $PendingImage ${ABSENT} +1 unsafe
!ifndef TEST_SANDBOX
    IfFileExists "$SMPROGRAMS\${PRODUCT}.lnk" unsafe
    ReadRegStr $0 HKCU "${REGKEY}" "DisplayIcon"
    StrCmp $0 "" +1 unsafe
!endif
    StrCpy $Operation "fresh"
    Goto consent
  update:
    StrCmp $PriorImage ${ABSENT} +1 unsafe
    StrCmp $PendingImage ${ABSENT} +2
    StrCmp $PendingImage ${NEW} +1 unsafe
    StrCpy $Operation "upgrade"
    Goto registration
  revert:
    StrCmp $PriorImage ${OLD} +1 unsafe
    StrCmp $PendingImage ${ABSENT} +1 unsafe
    StrCpy $Operation "rollback"
    Goto registration
  recover:
    ; The prior name was retired, but the replacement never became live.
    ; Never publish an unconfirmed or damaged staged candidate on recovery.
    StrCpy $Operation "recover"
  registration:
!ifndef TEST_SANDBOX
    ReadRegStr $0 HKCU "${REGKEY}" "DisplayIcon"
    StrCmp $0 "${TARGET}\AnkiDesk.exe" +1 unsafe
    ReadRegStr $0 HKCU "${REGKEY}" "UninstallString"
    StrCmp $0 '$\"${TARGET}\Uninstall.exe$\"' +1 unsafe
!endif
  consent:
!ifdef TEST_SANDBOX
    ; The integration fixture cannot address user folders or registry entries.
    ; Explicit scenario names take the place of clicks only in this build.
    StrCpy $Scenario "fresh"
    IfFileExists "${ROOT}\.scenario" +1 checkScenario
    FileOpen $0 "${ROOT}\.scenario" r
    FileRead $0 $Scenario
    FileClose $0
    checkScenario:
    StrCmp $Scenario $Operation approved
    StrCmp $Operation "upgrade" +1 unsafe
    StrCmp $Scenario "fail-before-publish" approved
    StrCmp $Scenario "fail-after-publish" approved
    StrCmp $Scenario "interrupt-after-retire" approved unsafe
!else
    StrCmp $Operation "fresh" approved
    StrCmp $Operation "upgrade" 0 +3
    MessageBox MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION "确认升级 AnkiDesk 原生预览版？$\r$\n请先退出程序。保留一份已验证的旧程序，再次运行此安装包可还原。账号和文件不变。" IDYES approved
    Goto cancelled
    StrCmp $Operation "rollback" 0 +3
    MessageBox MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION "还原到上次安装的原生预览版？$\r$\n当前程序将被移除。只还原程序，不回退账号、设置或文件。" IDYES approved
    Goto cancelled
    MessageBox MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION "检测到中断的升级。是否恢复已校验的上一个程序目录？不会运行未完成的安装。" IDYES approved
    cancelled:
    SetErrorLevel 2
    Abort "已取消，未替换程序。"
!endif
  approved:
    ; Release any working-directory lock on the image before switching names.
    SetOutPath "${ROOT}"
    StrCmp $Operation "recover" restorePrevious
    StrCmp $Operation "rollback" rollback
    StrCmp $PendingImage ${NEW} staged
    System::Call 'kernel32::CreateDirectoryW(w "${STAGE}", p 0) i.r0'
    IntCmp $0 0 unsafe
    StrCpy $INSTDIR "${STAGE}"
    !insertmacro CheckDirectory "$INSTDIR"
    ClearErrors
    !include "${BUILD}/install.nsh"
    IfErrors unsafe
    SetOutPath "$INSTDIR"
!ifdef TEST_SANDBOX
    File "${BUILD}/.installer-test"
!endif
    System::Call 'kernel32::CopyFileW(w "$PLUGINSDIR\Uninstall.exe", w "$INSTDIR\Uninstall.exe", i 1) i.r0'
    IntCmp $0 0 unsafe
    FileOpen $0 "$INSTDIR\.ankidesk-preview" w
    FileWrite $0 "io.github.ankidesk.native.preview/${SETUP_VERSION}"
    FileClose $0
    IfErrors unsafe
    SetOutPath "${ROOT}"
  staged:
    !insertmacro RequireImage stage ${NEW} unsafe
    !insertmacro RequireImage previous ${ABSENT} unsafe
    StrCmp $Operation "fresh" publish
    !insertmacro RequireImage live ${OLD} unsafe
    ClearErrors
    Rename "${TARGET}" "${PREVIOUS}"
    IfErrors unsafe
!ifdef TEST_SANDBOX
    StrCmp $Scenario "interrupt-after-retire" interrupted
    StrCmp $Scenario "fail-before-publish" undoRetire
!endif
  publish:
    ClearErrors
    Rename "${STAGE}" "${TARGET}"
    IfErrors undoRetire
!ifdef TEST_SANDBOX
    StrCmp $Scenario "fail-after-publish" undoPublish
!endif
    !insertmacro RequireImage live ${NEW} undoPublish
    StrCmp $Operation "fresh" integrate
!ifndef TEST_SANDBOX
    ClearErrors
    WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${SETUP_VERSION}"
    IfErrors undoPublish
!endif
    Goto done

  undoPublish:
    ClearErrors
    Rename "${TARGET}" "${STAGE}"
    IfErrors interrupted
  undoRetire:
    StrCmp $Operation "fresh" unsafe
    !insertmacro RequireImage previous ${OLD} interrupted
    ClearErrors
    Rename "${PREVIOUS}" "${TARGET}"
    IfErrors interrupted
    !insertmacro RequireImage live ${OLD} interrupted
    SetErrorLevel 4
    Abort "升级未完成。已恢复原程序，可重新运行此安装包。"

  rollback:
    !insertmacro RequireImage previous ${OLD} unsafe
    !insertmacro RequireImage live ${NEW} unsafe
    ClearErrors
    Rename "${TARGET}" "${STAGE}"
    IfErrors unsafe
  restorePrevious:
    !insertmacro RequireImage previous ${OLD} restoreCandidate
    ClearErrors
    Rename "${PREVIOUS}" "${TARGET}"
    IfErrors restoreCandidate
    !insertmacro RequireImage live ${OLD} interrupted
!ifndef TEST_SANDBOX
    ClearErrors
    WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${PRIOR_VERSION}"
    IfErrors integration
!endif
    ; A complete interrupted stage can be reused after fresh consent. Only
    ; an explicit rollback requests disposal of the superseded program.
    StrCmp $Operation "rollback" +1 done
    !insertmacro RequireImage stage ${NEW} preserved
    !insertmacro Discard "${STAGE}"
    IfErrors preserved done
  restoreCandidate:
    StrCmp $Operation "rollback" +1 interrupted
    !insertmacro RequireImage stage ${NEW} interrupted
    ClearErrors
    Rename "${STAGE}" "${TARGET}"
    IfErrors interrupted
    Goto unsafe

  integrate:
!ifndef TEST_SANDBOX
    ClearErrors
    WriteRegStr HKCU "${REGKEY}" "DisplayName" "${PRODUCT}"
    WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${SETUP_VERSION}"
    WriteRegStr HKCU "${REGKEY}" "DisplayIcon" "${TARGET}\AnkiDesk.exe"
    WriteRegStr HKCU "${REGKEY}" "UninstallString" '$\"${TARGET}\Uninstall.exe$\"'
    WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
    WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1
    CreateShortcut "$SMPROGRAMS\${PRODUCT}.lnk" "${TARGET}\AnkiDesk.exe"
    IfErrors integration
!endif
    Goto done
  unsafe:
    SetErrorLevel 3
    Abort "安装目录、占用状态或文件校验未通过。请退出程序，检查安装目录及暂存目录后重试。"
  interrupted:
    SetErrorLevel 5
    Abort "切换未完成。请勿删除 ${PRIOR_SUFFIX} 目录，退出程序后重新运行此安装包恢复。"
  preserved:
    SetErrorLevel 6
    Abort "原程序已还原；未能安全清理 .installing，请手动检查。"
!ifndef TEST_SANDBOX
  integration:
    SetErrorLevel 7
    Abort "程序已写入，但系统登记失败。可从程序目录运行 Uninstall.exe。"
!endif
  done:
    StrCpy $INSTDIR "${TARGET}"
    SetErrorLevel 0
SectionEnd
