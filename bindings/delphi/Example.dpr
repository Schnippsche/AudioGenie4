// SPDX-License-Identifier: LGPL-2.1-or-later
// The example of the Delphi binding: reads and changes the tags of a file. Use a copy.     Usage: Example <audio file> <image file>
program Example;

{$APPTYPE CONSOLE}
{$IFDEF FPC}{$MODE DELPHIUNICODE}{$ENDIF}

uses
  {$IFDEF UNIX}cwstring,{$ENDIF}
  SysUtils, Classes, AudioGenie4;

// Text as UTF-8, whatever the code page of the console is.
procedure Print(const Text: string);
var
  Line: UTF8String;
  Bytes: RawByteString;
begin
  Line := UTF8Encode(Text);
  Bytes := Line;
  SetCodePage(Bytes, DefaultSystemCodePage, False);
  WriteLn(Bytes);
end;

function YesNo(Value: Boolean): string;
begin
  if Value then Result := 'yes' else Result := 'no';
end;

function Hex(const Bytes: TAg4Bytes): string;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to High(Bytes) do Result := Result + LowerCase(IntToHex(Bytes[I], 2));
end;

function LoadBytes(const Path: string): TAg4Bytes;
var
  Stream: TFileStream;
begin
  Stream := TFileStream.Create(Path, fmOpenRead or fmShareDenyWrite);
  try
    SetLength(Result, Stream.Size);
    if Stream.Size > 0 then Stream.ReadBuffer(Result[0], Stream.Size);
  finally
    Stream.Free;
  end;
end;

function Join(const Texts: TAg4Strings; const Separator: string): string;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to High(Texts) do
  begin
    if I > 0 then Result := Result + Separator;
    Result := Result + Texts[I];
  end;
end;

function OrNone(const Text: string): string;
begin
  if Text = '' then Result := '(none)' else Result := Text;
end;

var
  Path, Digest, Same: string;
  Image, Bytes: TAg4Bytes;
  Song: TAudioFile;
  Config: TAudioConfig;
  Audio: TAg4AudioProperties;
  Picture: TAg4PictureInfo;
  Results: TAg4BatchResults;
  TagId, Id: Int64;
  I: Integer;
begin
  Path := string(ParamStr(1));
  Image := LoadBytes(string(ParamStr(2)));

  Print('version ' + Ag4LibraryVersion);
  Song := TAudioFile.Create(Path);
  try
    Audio := Song.AudioProperties;
    Print('mpeg audio: ' + YesNo(Song.Identity.container = AG4_CONTAINER_MPEG_AUDIO));
    Print(Format('%d Hz, %d channel(s), %d ms', [Audio.sample_rate, Audio.channels, Audio.duration_ms]));
    Digest := Hex(Song.AudioDigest(AG4_DIGEST_MD5));
    Print('digest ' + Digest);

    // the general fields, and a field with a name of its own
    Song.SetField(AG4_FIELD_TITLE, 'Gr'#$00FC#$00DF'e aus '#$6771#$4EAC);
    Song.SetField(AG4_FIELD_ARTIST, 'An Artist');
    Song.SetField('MOOD', 'Calm');
    Print('edited title: ' + Song.GetEditedField(AG4_FIELD_TITLE));
    Print('changes: ' + YesNo(Song.HasChanges));
    Song.Save;

    // a picture goes into a tag
    TagId := 0;
    for Id in Song.TagIds do
      if (TagId = 0) and (Song.TagInfo(Id).type_ in [AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4]) then TagId := Id;
    Song.AddPicture(TagId, AG4_PICTURE_FRONT_COVER, Image, 'Front');
    Song.SetItemText(TagId, 'TXXX', '42', 'Answer');
    Song.Save;
  finally
    Song.Free;
  end;

  Song := TAudioFile.Create(Path);
  try
    Print('title: ' + Song.GetField(AG4_FIELD_TITLE));
    Print('artists: ' + Join(Song.GetFieldValues(AG4_FIELD_ARTIST), ', '));
    Print('mood: ' + Song.GetField('MOOD'));
    Print('composer: ' + OrNone(Song.GetField(AG4_FIELD_COMPOSER)));
    for TagId in Song.TagIds do
    begin
      Print(Format('tag of type %d', [Song.TagInfo(TagId).type_]));
      for Id in Song.ItemIds(TagId) do
        Print(Format('  %s [%s] = %s', [Song.ItemString(Id, AG4_ITEM_KEY), Song.ItemString(Id, AG4_ITEM_DESCRIPTION), Join(Song.ItemTexts(Id), ' / ')]));
    end;
    for Id in Song.PictureIds do
    begin
      Picture := Song.PictureInfo(Id);
      Bytes := Song.ReadPicture(Id);
      if (Length(Bytes) = Length(Image)) and CompareMem(@Bytes[0], @Image[0], Length(Image)) then Same := 'same bytes' else Same := 'OTHER BYTES';
      Print(Format('picture: %s, %d x %d, %d bytes, %s, %s', [Song.PictureString(Id, AG4_PICTURE_TEXT_MIME), Picture.width, Picture.height, Picture.size,
        Song.PictureString(Id, AG4_PICTURE_TEXT_DESCRIPTION), Same]));
    end;
    Print('audio unchanged: ' + YesNo(Hex(Song.AudioDigest(AG4_DIGEST_MD5)) = Digest));
    for Id in Song.PictureIds do Song.RemovePicture(Id);
    Song.RemoveField(AG4_FIELD_ARTIST);
    Song.Save;
    Print(Format('after the removal: %d picture(s), artist %s', [Length(Song.PictureIds), OrNone(Song.GetField(AG4_FIELD_ARTIST))]));
  finally
    Song.Free;
  end;

  try
    TAudioFile.Create(Path + '.missing').Free;
  except
    on E: EAudioGenie do Print('missing file: ' + Ag4StatusName(E.Status));
  end;

  Results := TAudioFile.OpenAll([Path, Path + '.missing']);
  for I := 0 to High(Results) do
    if Results[I].File_ = nil then
      Print('batch: ' + Ag4StatusName(Results[I].Status) + ', no file')
    else
    begin
      Print('batch: ' + Ag4StatusName(Results[I].Status) + ', ' + Results[I].File_.GetField(AG4_FIELD_TITLE));
      Results[I].File_.Free;
    end;

  Config := TAudioConfig.Create;
  try
    Print(Format('warnings of the configuration: %d', [Length(Config.Load('BatchThreads = 2'#10'NoSuchKey = 1'#10))]));
    Print(Format('batch threads: %d', [Config.GetInt(AG4_OPT_BATCH_THREADS)]));
  finally
    Config.Free;
  end;
end.
