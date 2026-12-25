# Samurai fixture assets

The unchanged model and texture come from the public Samurai tutorial archive linked by
the Puppet Warp bone-constraints guide. The `bone-animation-mask` fixture observes four
owners using the bind pose, base clip, cape clip and base followed by cape. Scripts read
animation frames and local bone matrices. The bind owner additionally applies one finite
angular impulse to bone 5 and checks that its same-frame pose remains unchanged.
It also applies positive and negative combined-axis impulses to bone 7, whose original
configuration limits relative rotation. These calls retain the same-frame pose and expose
the following constrained response; the model and texture bytes remain unchanged.
The original bone 6 enables downward gravity with mass 20 and the same relative angular
bounds. Existing samples expose its response and the resulting motion of child bone 7.

| File | SHA256 |
|---|---|
| `models/samurai_puppet.mdl` | `5802644f7a644242363ab7b1672fb608c9e705942f8d348dff675d91e915cbcd` |
| `materials/samurai.tex` | `e853b5f22e9c1aab5b4b582d857345d26262cdd0bddab8bd34519f07e01ab3a1` |

Archive SHA256: `b5b18a152640569163d6e72846678e1ee180aee985cb4bbd6e44b0d742f9557b`.
The local public documentation includes it at `.vuepress/public/samples/samurai_tutorial.zip`.
