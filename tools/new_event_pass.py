"""Make a high-entropy event registration code. Nothing is stored or uploaded."""
import hashlib
import secrets

if __name__ == "__main__":
    code = secrets.token_hex(16).upper()
    print("Private code for invited players (never post to public logs):", code)
    print("Digest for the authorized content editor:",
          hashlib.sha256(code.encode("ascii")).hexdigest())
