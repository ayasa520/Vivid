# Attachment consumer model

`models/attachment-body.mdl` is an unchanged model from locally installed wallpaper
`3363252053`, originally `models/身体部件_puppet.mdl`. Its SHA-256 is
`9efd34bec57ad4ee61186bc35121927518c526ba40b661c9dc9f76afa7205eab`.

The image-transform-blend fixture uses the model's authored attachment `头` with animation
disabled. A transparent reference layer supplies the attachment while two visible markers
consume the receiver's texture-space matrix. Existing transform and blending inputs remain
in the fixture. The model is required only for this input; no shared wallpaper assets or
installed files are modified.
