"""Compatibility surface for the retired automatic-click subsystem.

The current application never synthesizes clicks. Keep the two methods used by
legacy callers as no-ops so existing imports do not create an input thread.
"""


class Shooting:
    def submit(self, _in_scope, _activation_held):
        return None

    def shoot(self, _in_scope, _activation_held):
        return None


shooting = Shooting()
