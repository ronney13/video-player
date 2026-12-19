' Inicia o servidor de atualização do Video Player sem mostrar janela.
' Usado pela tarefa agendada "VideoPlayerUpdateServer".

Set fso = CreateObject("Scripting.FileSystemObject")
Set sh  = CreateObject("WScript.Shell")

script = fso.GetParentFolderName(WScript.ScriptFullName) & "\server.ps1"
sh.Run "powershell -NoProfile -ExecutionPolicy Bypass -File """ & script & """", 0, False
