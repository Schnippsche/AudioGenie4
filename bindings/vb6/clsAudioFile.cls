VERSION 1.0 CLASS
BEGIN
  MultiUse = -1  'True
  Persistable = 0  'NotPersistable
  DataBindingBehavior = 0  'vbNone
  DataSourceBehavior  = 0  'vbNone
  MTSTransactionMode  = 0  'NotAnMTSObject
END
Attribute VB_Name = "clsAudioFile"
Attribute VB_GlobalNameSpace = False
Attribute VB_Creatable = True
Attribute VB_PredeclaredId = False
Attribute VB_Exposed = False
' SPDX-License-Identifier: LGPL-2.1-or-later
' An audio file of AudioGenie4; needs modAudioGenie4.bas.
'
'     Dim song As New clsAudioFile
'     song.OpenFile "C:\Music\song.mp3"
'     Debug.Print song.GetField(AG4_FIELD_TITLE)
'     song.SetField AG4_FIELD_TITLE, "New title"
'     song.Save
'     song.CloseFile
'
' Changes are collected and written by Save; until then the reading functions show the file as it was opened.  A text that is not there is an empty string; then
' Ag4LastStatus is AG4_NOT_FOUND.  Errors are raised with Err.Raise; Ag4LastStatus holds the status.  IDs of tags, items and pictures are valid until the next save.
Option Explicit
Private mFile As Long

Private Sub Class_Terminate()
    CloseFile
End Sub

' The handle for the functions of modAudioGenie4.
Public Property Get Handle() As Long
    Handle = mFile
End Property

Public Sub OpenFile(ByVal path As String)
    Dim bytes() As Byte, e As Long, status As Long
    CloseFile
    bytes = Ag4Utf8(path)
    status = ag4_open(VarPtr(bytes(0)), 0, mFile, e)
    Ag4Check status, e
End Sub

Public Sub CloseFile()
    If mFile <> 0 Then ag4_close mFile
    mFile = 0
End Sub

' ---- the file

Friend Function Identity() As Ag4Identity
    Dim result As Ag4Identity, e As Long, status As Long
    result.struct_size = LenB(result)
    status = ag4_get_identity(mFile, result, e)
    Ag4Check status, e
    Identity = result
End Function

Friend Function AudioProperties() As Ag4AudioProperties
    Dim result As Ag4AudioProperties, e As Long, status As Long
    result.struct_size = LenB(result)
    status = ag4_get_audio_properties(mFile, result, e)
    Ag4Check status, e
    AudioProperties = result
End Function

Public Property Get DurationSeconds() As Double
    DurationSeconds = CDbl(Ag4ToNumber(AudioProperties().duration_ms)) / 1000
End Property

' What the analysis noticed, one line per entry.
Public Function Diagnostics() As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_diagnostics(mFile, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_diagnostics(mFile, VarPtr(b(0)), n, n, e)
    Diagnostics = Finish(status, b, n, e)
End Function

' A hash of the audio data alone, which stays the same when tags change (AG4_DIGEST_MD5, ...).
Public Function AudioDigest(ByVal algorithm As Long) As Byte()
    Dim result() As Byte, scheme As Long, e As Long, status As Long
    ReDim result(IIf(algorithm = AG4_DIGEST_SHA256, 31, 15))
    status = ag4_audio_digest(mFile, algorithm, 0, VarPtr(result(0)), UBound(result) + 1, scheme, e)
    Ag4Check status, e
    AudioDigest = result
End Function

' ---- the general fields: the library finds the right tags

Public Function GetField(ByVal field As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_field(mFile, field, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_field(mFile, field, VarPtr(b(0)), n, n, e)
    GetField = Finish(status, b, n, e)
End Function

Public Function GetFieldCount(ByVal field As Long) As Long
    Dim e As Long, status As Long
    status = ag4_get_field_count(mFile, field, GetFieldCount, e)
    Ag4Check status, e
End Function

' One of several values, index from 0.
Public Function GetFieldValue(ByVal field As Long, ByVal index As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_field_value(mFile, field, index, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_field_value(mFile, field, index, VarPtr(b(0)), n, n, e)
    GetFieldValue = Finish(status, b, n, e)
End Function

' The value a field will have after the save.
Public Function GetEditedField(ByVal field As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_edited_field(mFile, field, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_edited_field(mFile, field, VarPtr(b(0)), n, n, e)
    GetEditedField = Finish(status, b, n, e)
End Function

Public Sub SetField(ByVal field As Long, ByVal value As String)
    Dim v() As Byte, e As Long, status As Long
    v = Ag4Utf8(value)
    status = ag4_set_field(mFile, field, VarPtr(v(0)), e)
    Ag4Check status, e
End Sub

Public Sub RemoveField(ByVal field As Long)
    Dim e As Long, status As Long
    status = ag4_remove_field(mFile, field, e)
    Ag4Check status, e
End Sub

' A field by its name, also one without a constant ("MOOD").
Public Function GetNamedField(ByVal fieldName As String) As String
    Dim k() As Byte, b() As Byte, n As Long, e As Long, status As Long
    k = Ag4Utf8(fieldName)
    ReDim b(255)
    status = ag4_get_named_field(mFile, VarPtr(k(0)), VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_named_field(mFile, VarPtr(k(0)), VarPtr(b(0)), n, n, e)
    GetNamedField = Finish(status, b, n, e)
End Function

Public Sub SetNamedField(ByVal fieldName As String, ByVal value As String)
    Dim k() As Byte, v() As Byte, e As Long, status As Long
    k = Ag4Utf8(fieldName)
    v = Ag4Utf8(value)
    status = ag4_set_named_field(mFile, VarPtr(k(0)), VarPtr(v(0)), e)
    Ag4Check status, e
End Sub

Public Sub RemoveNamedField(ByVal fieldName As String)
    Dim k() As Byte, e As Long, status As Long
    k = Ag4Utf8(fieldName)
    status = ag4_remove_named_field(mFile, VarPtr(k(0)), e)
    Ag4Check status, e
End Sub

' ---- single tags and their entries: collections of IDs (For Each id In song.TagIds)

Public Function TagIds() As Collection
    Dim ids() As Currency, count As Long, e As Long, status As Long
    status = ag4_list_tags(mFile, 0, 0, count, e)
    Ag4Check status, e
    ReDim ids(count)
    status = ag4_list_tags(mFile, VarPtr(ids(0)), count, count, e)
    Ag4Check status, e
    Set TagIds = ToCollection(ids, count)
End Function

Friend Function TagInfo(ByVal tagId As Currency) As Ag4TagInfo
    Dim result As Ag4TagInfo, e As Long, status As Long
    result.struct_size = LenB(result)
    status = ag4_get_tag_info(mFile, tagId, result, e)
    Ag4Check status, e
    TagInfo = result
End Function

' AG4_TAG_ID3V2_4, ...
Public Function TagType(ByVal tagId As Currency) As Long
    TagType = TagInfo(tagId).type_
End Function

' Makes a new tag and returns its ID.
Public Function AddTag(ByVal newType As Long) As Currency
    Dim e As Long, status As Long
    status = ag4_add_tag(mFile, newType, AddTag, e)
    Ag4Check status, e
End Function

Public Sub RemoveTag(ByVal tagId As Currency)
    Dim e As Long, status As Long
    status = ag4_remove_tag(mFile, tagId, e)
    Ag4Check status, e
End Sub

Public Function GetTagField(ByVal tagId As Currency, ByVal field As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_tag_field(mFile, tagId, field, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_tag_field(mFile, tagId, field, VarPtr(b(0)), n, n, e)
    GetTagField = Finish(status, b, n, e)
End Function

Public Sub SetTagField(ByVal tagId As Currency, ByVal field As Long, ByVal value As String)
    Dim v() As Byte, e As Long, status As Long
    v = Ag4Utf8(value)
    status = ag4_set_tag_field(mFile, tagId, field, VarPtr(v(0)), e)
    Ag4Check status, e
End Sub

Public Sub RemoveTagField(ByVal tagId As Currency, ByVal field As Long)
    Dim e As Long, status As Long
    status = ag4_remove_tag_field(mFile, tagId, field, e)
    Ag4Check status, e
End Sub

Public Function ItemIds(ByVal tagId As Currency) As Collection
    Dim ids() As Currency, count As Long, e As Long, status As Long
    status = ag4_list_items(mFile, tagId, 0, 0, count, e)
    Ag4Check status, e
    ReDim ids(count)
    status = ag4_list_items(mFile, tagId, VarPtr(ids(0)), count, count, e)
    Ag4Check status, e
    Set ItemIds = ToCollection(ids, count)
End Function

Friend Function ItemInfo(ByVal itemId As Currency) As Ag4ItemInfo
    Dim result As Ag4ItemInfo, e As Long, status As Long
    result.struct_size = LenB(result)
    status = ag4_get_item_info(mFile, itemId, result, e)
    Ag4Check status, e
    ItemInfo = result
End Function

' which: AG4_ITEM_KEY, AG4_ITEM_DESCRIPTION, AG4_ITEM_LANGUAGE, ...
Public Function ItemString(ByVal itemId As Currency, ByVal which As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_item_string(mFile, itemId, which, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_item_string(mFile, itemId, which, VarPtr(b(0)), n, n, e)
    ItemString = Finish(status, b, n, e)
End Function

Public Function ItemTextCount(ByVal itemId As Currency) As Long
    ItemTextCount = ItemInfo(itemId).text_count
End Function

Public Function ItemText(ByVal itemId As Currency, ByVal index As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_item_text(mFile, itemId, index, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_item_text(mFile, itemId, index, VarPtr(b(0)), n, n, e)
    ItemText = Finish(status, b, n, e)
End Function

' Changes or makes the entry with this key ("TPE4"; "TXXX" with a description) and returns its ID.
Public Function SetItemText(ByVal tagId As Currency, ByVal key As String, ByVal value As String, Optional ByVal description As String, Optional ByVal language As String) As Currency
    Dim k() As Byte, v() As Byte, d() As Byte, l() As Byte, e As Long, status As Long
    k = Ag4Utf8(key)
    v = Ag4Utf8(value)
    d = Ag4Utf8(description)
    l = Ag4Utf8(language)
    status = ag4_set_item_text(mFile, tagId, VarPtr(k(0)), IIf(Len(description) > 0, VarPtr(d(0)), 0), IIf(Len(language) > 0, VarPtr(l(0)), 0), VarPtr(v(0)), SetItemText, e)
    Ag4Check status, e
End Function

Public Sub RemoveItem(ByVal itemId As Currency)
    Dim e As Long, status As Long
    status = ag4_remove_item(mFile, itemId, e)
    Ag4Check status, e
End Sub

' ---- pictures

Public Function PictureIds() As Collection
    Dim ids() As Currency, count As Long, e As Long, status As Long
    status = ag4_list_pictures(mFile, 0, 0, count, e)
    Ag4Check status, e
    ReDim ids(count)
    status = ag4_list_pictures(mFile, VarPtr(ids(0)), count, count, e)
    Ag4Check status, e
    Set PictureIds = ToCollection(ids, count)
End Function

Friend Function PictureInfo(ByVal pictureId As Currency) As Ag4PictureInfo
    Dim result As Ag4PictureInfo, e As Long, status As Long
    result.struct_size = LenB(result)
    status = ag4_get_picture_info(mFile, pictureId, result, e)
    Ag4Check status, e
    PictureInfo = result
End Function

' which: AG4_PICTURE_TEXT_MIME, AG4_PICTURE_TEXT_DESCRIPTION, ...
Public Function PictureString(ByVal pictureId As Currency, ByVal which As Long) As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_picture_string(mFile, pictureId, which, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_picture_string(mFile, pictureId, which, VarPtr(b(0)), n, n, e)
    PictureString = Finish(status, b, n, e)
End Function

' The bytes of the image; an array without elements when the picture is empty.
Public Function ReadPicture(ByVal pictureId As Currency) As Byte()
    Dim result() As Byte, n As Long, e As Long, status As Long
    status = ag4_read_picture(mFile, pictureId, 0, 0, 0, n, e)
    Ag4Check status, e
    If n = 0 Then Exit Function
    ReDim result(n - 1)
    status = ag4_read_picture(mFile, pictureId, 0, VarPtr(result(0)), n, n, e)
    Ag4Check status, e
    ReadPicture = result
End Function

' Adds a picture to a tag; the bytes are stored as they are.  pictureType: AG4_PICTURE_FRONT_COVER, ...
Public Function AddPicture(ByVal tagId As Currency, ByVal pictureType As Long, image() As Byte, Optional ByVal description As String) As Currency
    Dim d() As Byte, e As Long, status As Long
    d = Ag4Utf8(description)
    status = ag4_add_picture(mFile, tagId, pictureType, IIf(Len(description) > 0, VarPtr(d(0)), 0), VarPtr(image(LBound(image))), UBound(image) - LBound(image) + 1, AddPicture, e)
    Ag4Check status, e
End Function

Public Sub RemovePicture(ByVal pictureId As Currency)
    Dim e As Long, status As Long
    status = ag4_remove_picture(mFile, pictureId, e)
    Ag4Check status, e
End Sub

' ---- saving: the audio data stay as they are

Public Function HasChanges() As Boolean
    Dim changed As Long
    Ag4Check ag4_has_changes(mFile, changed), 0
    HasChanges = (changed <> 0)
End Function

Public Sub DiscardChanges()
    Dim e As Long, status As Long
    status = ag4_discard_changes(mFile, e)
    Ag4Check status, e
End Sub

Public Sub Save()
    Dim report As Ag4SaveReport, e As Long, status As Long
    report.struct_size = LenB(report)
    status = ag4_save_changes(mFile, 0, report, e)
    Ag4Check status, e
End Sub

' The warnings and infos of the last save, one per line.
Public Function SaveMessages() As String
    Dim b() As Byte, n As Long, e As Long, status As Long
    ReDim b(255)
    status = ag4_get_save_messages(mFile, VarPtr(b(0)), 256, n, e)
    If Grow(status, b, n, e) Then status = ag4_get_save_messages(mFile, VarPtr(b(0)), n, n, e)
    SaveMessages = Finish(status, b, n, e)
End Function

' ---- helpers

' True when the buffer was too small: it is made larger, and the call has to be repeated.
Private Function Grow(ByVal status As Long, b() As Byte, ByVal needed As Long, e As Long) As Boolean
    If status <> AG4_BUFFER_TOO_SMALL Then Exit Function
    ag4_error_free e
    e = 0
    ReDim b(needed - 1)
    Grow = True
End Function

Private Function Finish(ByVal status As Long, b() As Byte, ByVal needed As Long, ByVal e As Long) As String
    If status = AG4_NOT_FOUND Then
        ag4_error_free e
        Ag4LastStatus = status
        Exit Function
    End If
    Ag4Check status, e
    Finish = Ag4Text(VarPtr(b(0)), needed - 1)
End Function

Private Function ToCollection(ids() As Currency, ByVal count As Long) As Collection
    Dim i As Long
    Set ToCollection = New Collection
    For i = 0 To count - 1
        ToCollection.Add ids(i)
    Next
End Function
