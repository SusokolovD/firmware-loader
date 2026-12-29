[Code]
const
  FwPathKey = 'Software\Firmware Loader\Installer';
  FwPathMarker = 'UserPathEntry';
  FwPathLimit = 32767;

function FwRegGetValue(Key: HKEY; Subkey, Name: String; Flags: DWORD;
  var Kind: DWORD; Buffer: String; var Bytes: DWORD): Longint;
  external 'RegGetValueW@advapi32.dll stdcall';

function FwExpandEnvironment(Source, Dest: String; Capacity: DWORD): DWORD;
  external 'ExpandEnvironmentStringsW@kernel32.dll stdcall';

procedure FwPathWarning(const Detail: String);
begin
  if CompareText(Copy(ActiveLanguage, 1, 2), 'ru') = 0 then
    Log('Firmware Loader. Проверьте пользовательскую переменную Path. ' + Detail)
  else
    Log('Firmware Loader. Check the user Path environment variable. ' + Detail);
end;

{ Сохраняем исходную строку REG_SZ или REG_EXPAND_SZ. Отличаем отсутствующее
  значение от отказа в доступе, повреждённых данных и слишком длинной строки. }
function FwReadString(const Subkey, Name: String; var Value: String; var Kind: DWORD): Boolean;
var
  Status: Longint;
  Bytes: DWORD;
begin
  Result := False;
  SetLength(Value, FwPathLimit);
  Bytes := 2 * FwPathLimit;
  Status := FwRegGetValue(HKCU, Subkey, Name, $10000006, Kind, Value, Bytes);
  if Status = 2 then
  begin
    Kind := 0;
    Value := '';
    Result := True;
    Exit;
  end;
  if (Status <> 0) or (Bytes < 2) or (Bytes > 2 * FwPathLimit) or (Bytes mod 2 <> 0) then
    Exit;
  SetLength(Value, (Bytes div 2) - 1);
  Result := (Pos(#0, Value) = 0) and ((Kind = 1) or (Kind = 2));
end;

{ Нормализация применяется только при поиске совпадений. }
function FwPathToken(Value: String; ExpandVars: Boolean): String;
var
  Buffer: String;
  N: DWORD;
begin
  if ExpandVars and (Pos('%', Value) > 0) then
  begin
    SetLength(Buffer, FwPathLimit);
    N := FwExpandEnvironment(Value, Buffer, FwPathLimit);
    if (N > 0) and (N <= FwPathLimit) then
      Value := Copy(Buffer, 1, N - 1);
  end;
  Value := Trim(RemoveQuotes(Trim(Value)));
  StringChangeEx(Value, '/', '\', True);
  Result := RemoveBackslashUnlessRoot(Value);
end;

{ Ищем старую запись дословно. Для нового пути учитываем кавычки, регистр
  и переменные среды. Разделители внутри кавычек остаются частью записи. }
function FwFindEntries(const Value, Owned, Wanted: String; ExpandVars: Boolean;
  var OwnedAt: Integer; var AlreadyPresent: Boolean): Boolean;
var
  First, I: Integer;
  Token, List: String;
  Quoted: Boolean;
begin
  OwnedAt := 0;
  AlreadyPresent := False;
  First := 1;
  Quoted := False;
  List := Value + ';';
  for I := 1 to Length(List) do
  begin
    if List[I] = '"' then
      Quoted := not Quoted;
    if (List[I] = ';') and not Quoted then
    begin
      Token := Copy(List, First, I - First);
      if (Owned <> '') and (Token = Owned) then
        OwnedAt := First;
      if CompareText(FwPathToken(Token, ExpandVars), Wanted) = 0 then
        AlreadyPresent := True;
      First := I + 1;
    end;
  end;
  Result := not Quoted;
end;

function FwWritePath(const Value: String; Kind: DWORD): Boolean;
begin
  if Kind = 0 then
    Result := RegDeleteValue(HKCU, 'Environment', 'Path')
  else if Kind = 2 then
    Result := RegWriteExpandStringValue(HKCU, 'Environment', 'Path', Value)
  else
    Result := RegWriteStringValue(HKCU, 'Environment', 'Path', Value);
end;

procedure FwUpdatePath(AddEntry, Uninstalling: Boolean);
var
  Original, Updated, OldTag, NewTag, Wanted, Owned, Check: String;
  Kind, NewKind, TagKind, CheckKind: DWORD;
  Start, Count: Integer;
  Present, Saved: Boolean;
begin
  Wanted := FwPathToken(ExpandConstant('{app}'), False);
  if not FwReadString(FwPathKey, FwPathMarker, OldTag, TagKind) then
  begin
    FwPathWarning('HKCU\' + FwPathKey);
    Exit;
  end;
  if (TagKind = 0) and not AddEntry then
    Exit;

  { В маркере хранится только способ добавления записи и сама запись.
    N — переменной не было, S — добавили разделитель, P — дописали путь. }
  Owned := Copy(OldTag, 2, Length(OldTag));
  if (TagKind <> 0) and ((TagKind <> 1) or (Owned = '') or
    (Pos(Copy(OldTag, 1, 1), 'NSP') = 0) or (Pos(';', Owned) <> 0)) then
  begin
    FwPathWarning(FwPathMarker);
    Exit;
  end;
  if Uninstalling and (CompareText(Owned, Wanted) <> 0) then
    Exit;

  if not FwReadString('Environment', 'Path', Original, Kind) then
  begin
    FwPathWarning('HKCU\Environment\Path');
    Exit;
  end;
  if (Wanted = '') or (Pos(';', Wanted) > 0) or (Pos('"', Wanted) > 0) or
    ((Kind <> 1) and (Pos('%', Wanted) > 0)) or
    not FwFindEntries(Original, Owned, Wanted, Kind = 2, Start, Present) then
  begin
    FwPathWarning('Path / {app}');
    Exit;
  end;

  { При обновлении в том же каталоге оставляем свою запись на прежнем месте. }
  if AddEntry and (Start > 0) and (CompareText(Owned, Wanted) = 0) then
    Exit;

  Updated := Original;
  NewKind := Kind;
  NewTag := '';
  if Start > 0 then
  begin
    Count := Length(Owned);
    if (Start > 1) and (OldTag[1] = 'S') then
    begin
      Start := Start - 1;
      Count := Count + 1;
    end
    else if Start + Count <= Length(Updated) then
      Count := Count + 1;
    Delete(Updated, Start, Count);
    if (Updated = '') and (OldTag[1] = 'N') then
      NewKind := 0;
  end;

  if AddEntry and not Present then
  begin
    if NewKind = 0 then
    begin
      NewTag := 'N' + Wanted;
      NewKind := 2;
    end
    else if (Updated <> '') and (Copy(Updated, Length(Updated), 1) <> ';') then
    begin
      NewTag := 'S' + Wanted;
      Updated := Updated + ';';
    end
    else
      NewTag := 'P' + Wanted;
    Updated := Updated + Wanted;
  end;
  if (Updated = Original) and (OldTag = NewTag) then
    Exit;

  { Не перезаписываем параллельные изменения. }
  if (Length(Updated) >= FwPathLimit) or
    not FwReadString(FwPathKey, FwPathMarker, Check, CheckKind) or
    (CheckKind <> TagKind) or (Check <> OldTag) or
    not FwReadString('Environment', 'Path', Check, CheckKind) or
    (CheckKind <> Kind) or (Check <> Original) then
  begin
    FwPathWarning('Path / ' + FwPathMarker);
    Exit;
  end;
  if Updated <> Original then
  begin
    if not FwWritePath(Updated, NewKind) then
    begin
      FwPathWarning('HKCU\Environment\Path');
      Exit;
    end;
  end;

  if NewTag = '' then
    Saved := RegDeleteValue(HKCU, FwPathKey, FwPathMarker)
  else
    Saved := RegWriteStringValue(HKCU, FwPathKey, FwPathMarker, NewTag);
  if not Saved then
  begin
    FwPathWarning(FwPathMarker);
    if (Updated <> Original) and FwReadString('Environment', 'Path', Check, CheckKind) and
      (CheckKind = NewKind) and (Check = Updated) then
    begin
      if not FwWritePath(Original, Kind) then
        FwPathWarning('HKCU\Environment\Path');
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    FwUpdatePath(WizardIsTaskSelected('addpath'), False);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    FwUpdatePath(False, True);
end;
